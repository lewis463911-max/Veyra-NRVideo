#pragma once
// EdgeHistory: real scenery in the ambient-edges side bars (option 边缘画面延展,
// PreviewView::edgeHistory, off by default). Content that scrolled off the
// picture's edges is tracked by per-edge camera motion and drawn back into the
// bars over the ambient glow, fading back to the glow with age. The algorithm
// and its passes are described in shaders/EdgeFill.hlsli; this class only owns
// the GPU objects and records the passes into the presentation list.
//
// Ported from Techyyy410/Veyra-NRVideo EdgeFill (commits 5048575e, 19291018),
// GPL-3.0. Differences: no EdgeFill.ini / VEYRA_EDGE_FILL; the view carries the
// switch and the strength; GPU objects are created on first use, so the option
// costs nothing while it is off; the composite reads a per-real-frame resolved
// bar texture (one fetch per bar pixel) and blends over our glow, not over a
// mirrored fill. Any failure turns it off for the session on that device and
// the plain glow keeps working; the user's setting is never changed.
#include "veyra/Log.h"
#include "veyra/pipeline/GpuPassUtils.h"
#include <algorithm>
#include <array>
#include <bit>
#include <cmath>
#include <cstdint>
#include <format>
#include <vector>

namespace veyra::engine {

class EdgeHistory {
public:
    // Fixed tuning. Hold and fade are short (about 0.7 s each at 30 fps) so
    // scenery that is no longer being tracked leaves the bars quickly; the
    // fork's 90 / 150 held stale, smeared patches for several seconds. The
    // bottom-left exclusion rect keeps a
    // GTA-style minimap out of the canvases where the learned mask cannot see it.
    static constexpr float kHoldFrames=20,kFadeFrames=20;     // real frames
    static constexpr float kBlurNear=0.5f,kBlurFar=7.0f;        // canvas texels
    static constexpr float kBand=0.30f,kMaskThreshold=0.35f;
    static constexpr std::array<float,4> kExclude0{0.0f,0.78f,0.20f,1.0f};
    static constexpr std::array<float,4> kExclude1{0.0f,0.0f,0.0f,0.0f};

    // VideoPresenter::open: the graph's two real-frame slots. Rebinds their views
    // when the GPU objects already exist (the queue is drained by then, like the
    // blit heap that open() rewrites at the same point); otherwise only records
    // them for the first ensure().
    void bind(ID3D12Device* device,ID3D12Resource* frame0,ID3D12Resource* frame1,
              DXGI_FORMAT frameFormat,unsigned workWidth,unsigned workHeight) {
        if(device!=device_){release();failed_=false;device_=device;}
        frames_={frame0,frame1};frameFormat_=frameFormat;
        const unsigned pictureW=workWidth&&workHeight?
            std::max(64u,unsigned(std::lround(kPictureH*double(workWidth)/workHeight/4.0))*4u):0u;
        if(pictureW!=pictureW_){pictureW_=pictureW;texturesReady_=false;}
        resetPending_=true;
        if(heap_&&texturesReady_)writeSourceViews();
    }
    void release() {
        for(auto* p:{&luma_,&search_,&solve_,&mask_,&update_,&copy_,&resolve_})*p={};
        compositeRoot_.Reset();compositePso_.Reset();compositeFormat_=DXGI_FORMAT_UNKNOWN;
        heap_.Reset();for(auto& r:textures_)r.Reset();
        texturesReady_=false;resetPending_=true;
    }
    // Creates whatever is missing. False (and silent from then on) if anything
    // failed on this device; the caller keeps the plain glow.
    bool ensure(DXGI_FORMAT targetFormat) {
        if(failed_||!device_||!frames_[0]||!frames_[1]||!pictureW_)return false;
        if(!heap_&&!createPasses())return fail("pipeline creation");
        if(!texturesReady_){
            if(!createResources())return fail("resource allocation");
            writeSourceViews();texturesReady_=true;
            log::info("edge-history",std::format("canvas {}x{} picture {}x{} analysis {}x{} bars up to {} texels",
                kCanvasW,kCanvasH,pictureW_,kPictureH,pictureW_/2,kPictureH/2,kResolveW));
        }
        if(targetFormat!=compositeFormat_){
            compositePso_.Reset();compositeFormat_=targetFormat;
            if(!createComposite())return fail("composite pipeline");
        }
        return true;
    }

    // A new real source frame: motion, mask, canvas update and bar resolve.
    // `slot` is the video frame slot (0 or 1); `source` must be in COMMON and is
    // left there. `barExtent` is the widest bar in picture widths. reset drops the
    // history (the bars were not shown for a while). Every resource ends the list
    // in the state it started in, so a recorded list that is never submitted
    // leaves nothing out of step.
    void update(ID3D12GraphicsCommandList* list,unsigned slot,ID3D12Resource* source,bool linearInput,bool reset,float barExtent) {
        if(!texturesReady_||!heap_||slot>1||!source)return;
        std::array<D3D12_RESOURCE_BARRIER,3> b{};
        for(auto& x:b){x.Type=D3D12_RESOURCE_BARRIER_TYPE_TRANSITION;x.Transition.Subresource=D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES;}
        b[0].Transition.pResource=source;
        b[0].Transition.StateBefore=D3D12_RESOURCE_STATE_COMMON;b[0].Transition.StateAfter=D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE;
        for(unsigned i=0;i<2;++i){
            b[1+i].Transition.pResource=textures_[ResolveL+i].Get();
            b[1+i].Transition.StateBefore=D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE;b[1+i].Transition.StateAfter=D3D12_RESOURCE_STATE_UNORDERED_ACCESS;
        }
        list->ResourceBarrier(UINT(b.size()),b.data());
        ID3D12DescriptorHeap* heaps[]={heap_.Get()};list->SetDescriptorHeaps(1,heaps);
        const unsigned qW=pictureW_/4,qH=kPictureH/4;
        const unsigned bandTexels=unsigned(kBand*pictureW_);
        const float extentTexels=std::clamp(barExtent,0.0f,8.0f)*float(pictureW_);
        const unsigned resolveW=std::min(kResolveW,unsigned(std::ceil(extentTexels))+1u);
        constants_={pictureW_/2,kPictureH/2,qW,qH, kCanvasW,kCanvasH,pictureW_,kPictureH,
                    0,linearInput?1u:0u,bandTexels,(reset||resetPending_)?1u:0u,
                    std::bit_cast<uint32_t>(kMaskThreshold),0,0,0};
        for(unsigned i=0;i<4;++i){
            constants_[16+i]=std::bit_cast<uint32_t>(kExclude0[i]);
            constants_[20+i]=std::bit_cast<uint32_t>(kExclude1[i]);
        }
        constants_[24]=resolveW;constants_[25]=std::bit_cast<uint32_t>(extentTexels);
        constants_[26]=std::bit_cast<uint32_t>(kHoldFrames);constants_[27]=std::bit_cast<uint32_t>(kFadeFrames);
        constants_[28]=std::bit_cast<uint32_t>(kBlurNear);constants_[29]=std::bit_cast<uint32_t>(kBlurFar);
        resetPending_=false;
        const auto gpu=heap_->GetGPUDescriptorHandleForHeapStart().ptr;
        const auto run=[&](const pipeline::ComputePass& pass,unsigned mode,unsigned x,unsigned y,unsigned z){
            constants_[8]=mode;
            list->SetComputeRootSignature(pass.rootSig.Get());list->SetPipelineState(pass.pso.Get());
            list->SetComputeRoot32BitConstants(0,kConstants,constants_.data(),0);
            list->SetComputeRootDescriptorTable(1,{gpu+size_t(slot)*increment_});
            list->SetComputeRootDescriptorTable(2,{gpu+size_t(kSrvSlots)*increment_});
            list->Dispatch(x,y,z);
            D3D12_RESOURCE_BARRIER uav{};uav.Type=D3D12_RESOURCE_BARRIER_TYPE_UAV;uav.UAV.pResource=nullptr;
            list->ResourceBarrier(1,&uav);
        };
        run(luma_,0,(qW+7)/8,(qH+7)/8,1);
        run(search_,0,kCoarseCount+1,1,2);
        run(solve_,0,1,1,1);
        run(search_,1,kRefineCount,1,2);
        run(solve_,1,1,1,1);
        run(mask_,0,(qW+7)/8,(qH+7)/8,1);
        run(update_,0,(bandTexels+2+7)/8,(kPictureH+2+7)/8,2);
        run(copy_,0,(qW+7)/8,(qH+7)/8,1);
        run(resolve_,0,(resolveW+7)/8,(kPictureH+7)/8,2);
        resolvedW_=resolveW;
        for(auto& x:b)std::swap(x.Transition.StateBefore,x.Transition.StateAfter);
        list->ResourceBarrier(UINT(b.size()),b.data());
    }

    // After the ambient blit, on its bound render target and viewport. dims are
    // PresentBlit's 20 constants for this present; each rect is one side bar in
    // buffer pixels (an empty rect is skipped). Leaves its own root signature,
    // pipeline, heap and scissor bound: the caller restores its state.
    void compose(ID3D12GraphicsCommandList* list,const float* dims,float strength,const D3D12_RECT& left,const D3D12_RECT& right) {
        if(!texturesReady_||!compositePso_||!resolvedW_)return;
        std::array<float,kCompositeConstants> c{};
        std::copy(dims,dims+20,c.begin());
        c[20]=float(pictureW_);c[21]=float(resolvedW_);c[22]=std::clamp(strength,0.0f,1.0f);c[23]=float(kPictureH);
        ID3D12DescriptorHeap* heaps[]={heap_.Get()};list->SetDescriptorHeaps(1,heaps);
        list->SetGraphicsRootSignature(compositeRoot_.Get());list->SetPipelineState(compositePso_.Get());
        list->SetGraphicsRoot32BitConstants(0,kCompositeConstants,c.data(),0);
        list->SetGraphicsRootDescriptorTable(1,{heap_->GetGPUDescriptorHandleForHeapStart().ptr+size_t(kResolveSrvSlot)*increment_});
        list->IASetPrimitiveTopology(D3D_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
        for(const auto* r:{&left,&right}){
            if(r->right<=r->left||r->bottom<=r->top)continue;
            list->RSSetScissorRects(1,r);
            list->DrawInstanced(3,1,0,0);
        }
    }

private:
    // Keep in step with shaders/EdgeFill.hlsli.
    static constexpr unsigned kPictureH=1080,kCanvasW=2048,kCanvasH=1536,kResolveW=1024;
    static constexpr unsigned kCoarseCount=(2*40+1)*(2*10+1),kRefineCount=7*7;
    static constexpr unsigned kSrvSlots=2,kUavCount=13,kConstants=32,kCompositeConstants=24;
    enum Texture:unsigned{CurHalf,PrevHalf,CurQuarter,PrevQuarter,Mask,Sad,State,CanvasL,CanvasR,StampL,StampR,ResolveL,ResolveR,TextureCount};
    static_assert(TextureCount==kUavCount);
    // Heap: [0,1] real-frame SRVs, [2,2+13) UAVs, then the two resolve SRVs.
    static constexpr unsigned kResolveSrvSlot=kSrvSlots+kUavCount,kHeapSlots=kResolveSrvSlot+2;

    bool fail(const char* what) {
        log::warn("edge-history",std::format("{} failed; ambient edges keep the plain glow for this session",what));
        auto* device=device_;release();device_=device;failed_=true;
        return false;
    }
    void writeSourceViews() {
        const auto heap=heap_->GetCPUDescriptorHandleForHeapStart();
        for(unsigned i=0;i<2;++i)pipeline::makeSrv(device_,frames_[i],frameFormat_,{heap.ptr+size_t(i)*increment_});
    }
    static constexpr DXGI_FORMAT formatOf(unsigned t) {
        switch(t){
        case Sad:return DXGI_FORMAT_R32G32_FLOAT;
        case State:return DXGI_FORMAT_R32G32B32A32_FLOAT;
        case CanvasL:case CanvasR:case ResolveL:case ResolveR:return DXGI_FORMAT_R16G16B16A16_FLOAT;
        case StampL:case StampR:return DXGI_FORMAT_R32_UINT;
        default:return DXGI_FORMAT_R16_FLOAT;
        }
    }
    bool createPasses() {
        // The passes read their UAVs back (typed UAV loads beyond R32).
        for(const auto f:{DXGI_FORMAT_R16_FLOAT,DXGI_FORMAT_R32G32_FLOAT,DXGI_FORMAT_R32G32B32A32_FLOAT,DXGI_FORMAT_R16G16B16A16_FLOAT})
            if(!pipeline::supportsTypedUavLoad(device_,f)){log::warn("edge-history",std::format("typed UAV load unsupported for format {}",unsigned(f)));return false;}
        const auto make=[&](pipeline::ComputePass& pass,const char* file){
            std::vector<uint8_t> cs;
            return pipeline::loadShaderBytes(file,cs)&&pass.create(device_,cs,1,1,kUavCount,kConstants,0,true);
        };
        if(!make(luma_,"EdgeLuma.dxil")||!make(search_,"EdgeSearch.dxil")||!make(solve_,"EdgeSolve.dxil")||
           !make(mask_,"EdgeMask.dxil")||!make(update_,"EdgeUpdate.dxil")||!make(copy_,"EdgeCopy.dxil")||
           !make(resolve_,"EdgeResolve.dxil"))return false;
        D3D12_DESCRIPTOR_HEAP_DESC hd{};hd.Type=D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV;
        hd.NumDescriptors=kHeapSlots;hd.Flags=D3D12_DESCRIPTOR_HEAP_FLAG_SHADER_VISIBLE;
        if(FAILED(device_->CreateDescriptorHeap(&hd,IID_PPV_ARGS(&heap_))))return false;
        increment_=device_->GetDescriptorHandleIncrementSize(D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV);
        return true;
    }
    bool createResources() {
        const unsigned sizes[TextureCount][2]={
            {pictureW_/2,kPictureH/2},{pictureW_/2,kPictureH/2},{pictureW_/4,kPictureH/4},{pictureW_/4,kPictureH/4},
            {pictureW_/4,kPictureH/4},{kCoarseCount+1,2},{8,1},
            {kCanvasW,kCanvasH},{kCanvasW,kCanvasH},{kCanvasW,kCanvasH},{kCanvasW,kCanvasH},
            {kResolveW,kPictureH},{kResolveW,kPictureH}};
        const auto heap=heap_->GetCPUDescriptorHandleForHeapStart();
        resolvedW_=0;
        for(unsigned t=0;t<TextureCount;++t){
            D3D12_HEAP_PROPERTIES hp{};hp.Type=D3D12_HEAP_TYPE_DEFAULT;
            D3D12_RESOURCE_DESC td{};td.Dimension=D3D12_RESOURCE_DIMENSION_TEXTURE2D;
            td.Width=sizes[t][0];td.Height=sizes[t][1];td.DepthOrArraySize=1;td.MipLevels=1;
            td.Format=formatOf(t);td.SampleDesc.Count=1;td.Flags=D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS;
            textures_[t].Reset();
            // Committed resources start zeroed: stamp 0 = never written, frame 0,
            // resolve alpha 0 = glow only. The resolve textures rest readable by
            // the composite; everything else stays in UAV.
            const auto initial=t==ResolveL||t==ResolveR?D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE:D3D12_RESOURCE_STATE_UNORDERED_ACCESS;
            const HRESULT hr=device_->CreateCommittedResource(&hp,D3D12_HEAP_FLAG_NONE,&td,initial,nullptr,IID_PPV_ARGS(&textures_[t]));
            if(FAILED(hr)){log::error("edge-history",std::format("texture {} {}x{} hr=0x{:X}",t,sizes[t][0],sizes[t][1],unsigned(hr)));return false;}
            textures_[t]->SetName(L"Veyra edge history");
            pipeline::makeUav(device_,textures_[t].Get(),formatOf(t),{heap.ptr+size_t(kSrvSlots+t)*increment_});
        }
        for(unsigned i=0;i<2;++i)
            pipeline::makeSrv(device_,textures_[ResolveL+i].Get(),formatOf(ResolveL+i),{heap.ptr+size_t(kResolveSrvSlot+i)*increment_});
        return true;
    }
    bool createComposite() {
        std::vector<uint8_t> vs,ps;
        if(!pipeline::loadShaderBytes("EdgeHistoryComposite_vs.dxil",vs)||!pipeline::loadShaderBytes("EdgeHistoryComposite_ps.dxil",ps))return false;
        if(!compositeRoot_){
            D3D12_DESCRIPTOR_RANGE1 range{};
            range.RangeType=D3D12_DESCRIPTOR_RANGE_TYPE_SRV;range.NumDescriptors=2;
            range.Flags=D3D12_DESCRIPTOR_RANGE_FLAG_DESCRIPTORS_VOLATILE;
            D3D12_ROOT_PARAMETER1 rp[2]{};
            rp[0].ParameterType=D3D12_ROOT_PARAMETER_TYPE_32BIT_CONSTANTS;rp[0].ShaderVisibility=D3D12_SHADER_VISIBILITY_PIXEL;
            rp[0].Constants.ShaderRegister=0;rp[0].Constants.Num32BitValues=kCompositeConstants;
            rp[1].ParameterType=D3D12_ROOT_PARAMETER_TYPE_DESCRIPTOR_TABLE;rp[1].ShaderVisibility=D3D12_SHADER_VISIBILITY_PIXEL;
            rp[1].DescriptorTable.NumDescriptorRanges=1;rp[1].DescriptorTable.pDescriptorRanges=&range;
            D3D12_STATIC_SAMPLER_DESC sampler{};
            sampler.Filter=D3D12_FILTER_MIN_MAG_MIP_LINEAR;
            sampler.AddressU=sampler.AddressV=sampler.AddressW=D3D12_TEXTURE_ADDRESS_MODE_CLAMP;
            sampler.ComparisonFunc=D3D12_COMPARISON_FUNC_NEVER;sampler.MaxLOD=D3D12_FLOAT32_MAX;
            sampler.ShaderRegister=0;sampler.ShaderVisibility=D3D12_SHADER_VISIBILITY_PIXEL;
            D3D12_VERSIONED_ROOT_SIGNATURE_DESC rd{};rd.Version=D3D_ROOT_SIGNATURE_VERSION_1_1;
            rd.Desc_1_1.NumParameters=2;rd.Desc_1_1.pParameters=rp;
            rd.Desc_1_1.NumStaticSamplers=1;rd.Desc_1_1.pStaticSamplers=&sampler;
            pipeline::ComPtr<ID3DBlob> sig,err;
            if(FAILED(D3D12SerializeVersionedRootSignature(&rd,&sig,&err))||
               FAILED(device_->CreateRootSignature(0,sig->GetBufferPointer(),sig->GetBufferSize(),IID_PPV_ARGS(&compositeRoot_))))return false;
        }
        D3D12_GRAPHICS_PIPELINE_STATE_DESC pd{};
        pd.pRootSignature=compositeRoot_.Get();
        pd.VS={vs.data(),vs.size()};pd.PS={ps.data(),ps.size()};
        // Source-alpha blend over the glow; the target's alpha is left alone.
        auto& rt=pd.BlendState.RenderTarget[0];
        rt.BlendEnable=TRUE;
        rt.SrcBlend=D3D12_BLEND_SRC_ALPHA;rt.DestBlend=D3D12_BLEND_INV_SRC_ALPHA;rt.BlendOp=D3D12_BLEND_OP_ADD;
        rt.SrcBlendAlpha=D3D12_BLEND_ZERO;rt.DestBlendAlpha=D3D12_BLEND_ONE;rt.BlendOpAlpha=D3D12_BLEND_OP_ADD;
        rt.LogicOp=D3D12_LOGIC_OP_NOOP;
        rt.RenderTargetWriteMask=D3D12_COLOR_WRITE_ENABLE_RED|D3D12_COLOR_WRITE_ENABLE_GREEN|D3D12_COLOR_WRITE_ENABLE_BLUE;
        pd.SampleMask=UINT_MAX;
        pd.RasterizerState.FillMode=D3D12_FILL_MODE_SOLID;pd.RasterizerState.CullMode=D3D12_CULL_MODE_NONE;
        pd.RasterizerState.DepthClipEnable=TRUE;
        pd.PrimitiveTopologyType=D3D12_PRIMITIVE_TOPOLOGY_TYPE_TRIANGLE;
        pd.NumRenderTargets=1;pd.RTVFormats[0]=compositeFormat_;pd.SampleDesc.Count=1;
        return SUCCEEDED(device_->CreateGraphicsPipelineState(&pd,IID_PPV_ARGS(compositePso_.ReleaseAndGetAddressOf())));
    }

    ID3D12Device* device_=nullptr;
    std::array<ID3D12Resource*,2> frames_{};
    DXGI_FORMAT frameFormat_=DXGI_FORMAT_UNKNOWN,compositeFormat_=DXGI_FORMAT_UNKNOWN;
    unsigned pictureW_=0,resolvedW_=0;
    bool texturesReady_=false,failed_=false,resetPending_=true;
    pipeline::ComputePass luma_,search_,solve_,mask_,update_,copy_,resolve_;
    pipeline::ComPtr<ID3D12RootSignature> compositeRoot_;
    pipeline::ComPtr<ID3D12PipelineState> compositePso_;
    pipeline::ComPtr<ID3D12DescriptorHeap> heap_;
    UINT increment_=0;
    std::array<pipeline::ComPtr<ID3D12Resource>,TextureCount> textures_{};
    std::array<uint32_t,kConstants> constants_{};
};

}
