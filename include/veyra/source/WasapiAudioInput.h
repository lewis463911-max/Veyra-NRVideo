#pragma once
#include "veyra/sink/CaptureAudioSession.h"
#include "veyra/source/WasapiPacketClock.h"
#include <algorithm>
#include <cmath>
#include <memory>
#include <span>
#include <vector>

namespace veyra::source {
struct WasapiInputDevice {std::wstring name,id;};
struct WasapiInputMetrics {uint64_t packets=0,retries=0,timestampErrors=0,discontinuities=0;};
// SILENT packets may have a null driver pointer; the preallocated zero buffer
// preserves their actual frame count. Reject malformed/oversized packets.
inline const void* wasapiPacketData(const void* data,size_t bytes,bool silent,std::span<const uint8_t> zeros){
    if(!bytes||bytes>zeros.size())return nullptr;
    return silent?zeros.data():data;
}
class WasapiAudioInput {
public:
    WasapiAudioInput();~WasapiAudioInput();
    static std::vector<WasapiInputDevice> devices(bool virtualSpeaker=false, bool includeDisabled=false); // enumerate only, never capture
    bool configure(std::wstring endpointId, bool virtualSpeaker=false);
    bool start();void stop();
    void setGain(float);void setSync(unsigned,int);
    void videoPresented(double hostAxisPtsMs,int64_t host100ns,std::optional<int64_t> arrival100ns={});
    void videoReset(bool resetAudio);
    sink::CaptureAudioState snapshot()const;
    WasapiInputMetrics metrics()const;
private:
    struct Impl;std::unique_ptr<Impl> p_;
};
}
