#pragma once
#include <algorithm>
#include <cmath>
#include <utility>
namespace veyra::engine {
struct PreviewView {
    float zoom=1,centerX=.5f,centerY=.5f;
    // Preserve UI IDs 0=fit, 1=native pixels, 2=fill; append stretch/ratios.
    int mode=0;
    double displayAspect=0;
    // Container display rotation, clockwise. View centers live in the oriented
    // picture; processing/protection and estimated motion keep coded coordinates.
    int rotationDegrees=0;
    // Session-local user offset; source DAR already includes container rotation.
    unsigned userQuarterTurns=0;
    static constexpr int kAdaptiveWideMode=7;
    // Fit geometry; the presenter fills the bars with a soft, dim continuation
    // of the picture edges so the side areas carry colour without any warping.
    static constexpr int kAmbientEdgesMode=8;
    // One uniform scale on each axis: part of the gap is closed by an even
    // horizontal stretch, the rest by a small vertical crop. No spatial warp.
    static constexpr int kBalancedFillMode=9;
    static constexpr int kMaxMode=kBalancedFillMode;
    int adaptivePreservation=87,adaptiveZoom=0;
    // Adaptive ultrawide curve: 0 = classic (smooth stretch across the whole width),
    // 1 = comfort (exact 1:1 centre of adaptiveCentre % of the screen width, a C1
    // cubic ramp outside it, zoom trims top/bottom only, stretched sides softened
    // by adaptiveSoften %). Comfort is a separate shader variant (PresentComfort_ps).
    static constexpr int kAdaptiveClassic=0,kAdaptiveComfort=1;
    int adaptiveProfile=kAdaptiveClassic,adaptiveCentre=25,adaptiveSoften=50;
    int balancedStretch=50;
    // Ambient edges: real scenery history in the side bars (边缘画面延展, EdgeHistory).
    // Off by default; edgeHistoryStrength is its opacity over the glow in percent.
    static constexpr int kEdgeHistoryStrengthMin=10,kEdgeHistoryStrengthMax=100;
    bool edgeHistory=false;
    int edgeHistoryStrength=kEdgeHistoryStrengthMax;
    static int clampEdgeHistoryStrength(int v){return std::clamp(v,kEdgeHistoryStrengthMin,kEdgeHistoryStrengthMax);}
    unsigned quarterTurns()const {
        const int angle=((rotationDegrees%360)+360)%360;
        return ((angle%90==0?unsigned(angle/90):0)+userQuarterTurns)%4;
    }
    void rotateClockwise(){userQuarterTurns=(userQuarterTurns+1)%4;zoom=1;centerX=centerY=.5f;}
    std::pair<float,float> sourceUv(float u,float v)const {
        switch(quarterTurns()){
        case 1:return {v,1-u};case 2:return {1-u,1-v};case 3:return {1-v,u};default:return {u,v};
        }
    }
    std::pair<float,float> displayUv(float u,float v)const {
        switch(quarterTurns()){
        case 1:return {1-v,u};case 2:return {1-u,1-v};case 3:return {v,1-u};default:return {u,v};
        }
    }
    bool operator==(const PreviewView&)const=default;
    double aspect(float iw,float ih)const{
        const auto oriented=[this](double a){return userQuarterTurns&1?1/a:a;};
        if(mode==4)return oriented(16.0/9);if(mode==5)return oriented(4.0/3);if(mode==6)return oriented(21.0/9);
        if(quarterTurns()&1)std::swap(iw,ih);
        return mode!=1&&std::isfinite(displayAspect)&&displayAspect>0?oriented(displayAspect):ih>0?double(iw)/ih:0;
    }
    // Comfort curve in half-width units: screen X in [-1,1] maps to source S in [-1,1].
    // |X| <= c: S = kX (exact 1:1 against the vertical scale). Outside, with u = |S|-kc:
    //   |X| = c + u/k + b u^3,  b = (1-1/k)/(1-kc)^3,
    // so the local stretch k*dX/dS = 1 + 3bk u^2 rises smoothly from 1 (no seam) to
    // 1 + 3(k-1)/(1-kc) at the screen edge. k = rendered width / 1:1 picture width.
    struct ComfortCurve {
        float k=1,c=0,b=0;
        bool active()const{return k>1.0001f;}
        float maxStretch()const{return active()?1+3*(k-1)/(1-k*c):1.0f;}
        // Screen u -> source u. Numerically stable real root of b u^3 + u/k - d = 0.
        float source(float u)const{
            if(!active())return u;
            const double X=2.0*u-1.0,ax=std::abs(X);
            double S;
            if(ax<=c)S=k*ax;
            else{
                const double d=ax-c,kb=double(k)*b,q=std::sqrt(3.0*kb);
                S=double(k)*c+2.0/q*std::sinh(std::asinh(1.5*d*k*q)/3.0);
            }
            return float(.5+.5*(X<0?-S:S));
        }
        // Source u -> screen u (exact inverse; extends past the edges for hit tests).
        float screen(float s)const{
            if(!active())return s;
            const double S=2.0*s-1.0,as=std::abs(S),kc=double(k)*c;
            const double X=as<=kc?as/k:c+(as-kc)/k+b*std::pow(as-kc,3.0);
            return float(.5+.5*(S<0?-X:X));
        }
        // Local stretch at source u: 1 in the centre, maxStretch() at the edges.
        float stretch(float s)const{
            if(!active())return 1.0f;
            const double u=std::max(0.0,std::abs(2.0*s-1.0)-double(k)*c);
            return float(1.0+3.0*b*k*u*u);
        }
    };
    ComfortCurve comfortCurve(float cw,float ch,float iw,float ih)const{
        if(mode!=kAdaptiveWideMode||adaptiveProfile!=kAdaptiveComfort)return {};
        const auto [rw,rh]=renderedSize(cw,ch,iw,ih);
        const double a=aspect(iw,ih);
        if(rw<=0||rh<=0||!(a>0))return {};
        ComfortCurve curve;
        curve.k=float(rw/(a*rh));
        if(!curve.active())return {};
        curve.c=std::clamp(adaptiveCentre/100.0f,0.0f,0.8f/curve.k);
        curve.b=float((1.0-1.0/curve.k)/std::pow(1.0-double(curve.k)*curve.c,3.0));
        return curve;
    }
    float toSourceU(float u,float cw,float ch,float iw,float ih)const{
        if(const auto curve=comfortCurve(cw,ch,iw,ih);curve.active())return curve.source(u);
        return remapWidth(u,adaptiveWidthRatio(cw,ch,iw,ih));
    }
    float toScreenU(float s,float cw,float ch,float iw,float ih)const{
        if(const auto curve=comfortCurve(cw,ch,iw,ih);curve.active())return curve.screen(s);
        return remapWidth(s,1.0f/adaptiveWidthRatio(cw,ch,iw,ih));
    }
    // Wider displays get a gentler horizontal stretch around the center.
    // The endpoint-preserving map's derivative at the center is this ratio.
    float adaptiveWidthRatio(float cw,float ch,float iw,float ih)const{
        if(mode!=kAdaptiveWideMode||adaptiveProfile==kAdaptiveComfort||ch<=0)return 1.0f;
        const double sourceWidth=aspect(iw,ih)*ch;
        if(sourceWidth<=0||cw<=sourceWidth)return 1.0f;
        return std::lerp(1.0f,float(std::min(cw/sourceWidth,3.0)),adaptivePreservation/100.0f);
    }
    // Reciprocal ratios give exact inverse maps. Extend linearly outside the
    // image so crop and overlay hit tests still recognize the black bars.
    static float remapWidth(float u,float ratio){
        if(ratio==1.0f)return u;
        const float x=2*u-1;
        const float a=std::min(std::abs(x),1.0f);
        return .5f+.5f*x*ratio/std::sqrt(1+(ratio*ratio-1)*a*a);
    }
    std::pair<float,float> renderedSize(float cw,float ch,float iw,float ih)const{
        if(cw<=0||ch<=0||iw<=0||ih<=0)return {0,0};
        const float orientedH=(quarterTurns()&1)?iw:ih;
        if(mode==1)return {(quarterTurns()&1?ih:iw)*zoom,orientedH*zoom};
        if(mode==3)return {cw*zoom,ch*zoom};
        const float virtualW=float(aspect(iw,ih))*orientedH;
        const float viewZoom=mode==kAdaptiveWideMode?zoom*(1.0f+adaptiveZoom*.01f):zoom;
        if(mode==kAdaptiveWideMode&&cw*orientedH>ch*virtualW){
            if(adaptiveProfile==kAdaptiveComfort){
                // Zoom trims top/bottom only (madVR NLS-style): the picture keeps the
                // full width, so every percent of zoom lowers the side stretch.
                const float h=std::min(ch*(1.0f+adaptiveZoom*.01f),cw*orientedH/virtualW);
                return {cw*zoom,h*zoom};
            }
            return {cw*viewZoom,ch*viewZoom};
        }
        if(mode==kBalancedFillMode&&cw*orientedH>ch*virtualW&&virtualW>0){
            // k = how much wider the client is than the picture. Width always
            // fills; height grows by k^(1-b), so the stretch is k^b overall.
            const float k=(cw*orientedH)/(ch*virtualW);
            const float b=std::clamp(balancedStretch,0,100)/100.0f;
            return {cw*zoom,ch*std::pow(k,1.0f-b)*zoom};
        }
        const float scale=(mode==2?std::max(cw/virtualW,ch/orientedH):std::min(cw/virtualW,ch/orientedH))*viewZoom;
        return {virtualW*scale,orientedH*scale};
    }
    // Ambient edges with the scenery history: how far the widest side bar reaches
    // past the picture, in picture widths (0 = no side bars to fill). Native,
    // unrotated presentation only; the bars must be at least 4 px each.
    float edgeHistoryBarExtent(float cw,float ch,float iw,float ih)const{
        if(mode!=kAmbientEdgesMode||!edgeHistory||quarterTurns()!=0||cw<=0||ch<=0)return 0.0f;
        const auto [rw,rh]=renderedSize(cw,ch,iw,ih);
        if(!(rw>0)||!(rh>0)||rw+8.0f>=cw)return 0.0f;
        return std::max(.5f*(cw/rw-1.0f),0.0f)+std::abs(centerX-.5f);
    }
    std::pair<float,float> sourcePoint(float x,float y,float cw,float ch,float iw,float ih)const{
        if(cw<=0||ch<=0||iw<=0||ih<=0)return {-1.0f,-1.0f};
        const auto [rw,rh]=renderedSize(cw,ch,iw,ih);
        const float u=centerX+(x-cw*.5f)/rw;
        return sourceUv(toSourceU(u,cw,ch,iw,ih),centerY+(y-ch*.5f)/rh);
    }
    std::pair<float,float> displayPoint(float u,float v,float cw,float ch,float iw,float ih)const{
        const auto [rw,rh]=renderedSize(cw,ch,iw,ih);
        const auto uv=displayUv(u,v);
        const float x=toScreenU(uv.first,cw,ch,iw,ih);
        return {cw*.5f+(x-centerX)*rw,ch*.5f+(uv.second-centerY)*rh};
    }
    void wheel(float steps,float x,float y,float clientW,float clientH,float imageW,float imageH){
        if(clientW<=0||clientH<=0||imageW<=0||imageH<=0||!std::isfinite(steps))return;
        const auto [rw,rh]=renderedSize(clientW,clientH,imageW,imageH);
        const float next=std::clamp(zoom*std::pow(1.2f,steps),.05f,64.0f);
        centerX+=(x-clientW*.5f)/rw*(1-zoom/next);
        centerY+=(y-clientH*.5f)/rh*(1-zoom/next);
        zoom=next;
    }
    void pan(float dx,float dy,float clientW,float clientH,float imageW,float imageH){
        if(clientW<=0||clientH<=0||imageW<=0||imageH<=0)return;
        const auto [rw,rh]=renderedSize(clientW,clientH,imageW,imageH);
        centerX-=dx/rw;centerY-=dy/rh;
    }
};
}
