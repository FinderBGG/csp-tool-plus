// Included inside the private runtime namespace, after exact host/bridge helpers.
namespace GpuPreparation {
using Service=BrushLabGpuPreparation::Service<BrushLabBridge::Job,BrushLabBridge::Pixel>;
Service* service=nullptr; // Pinned process lifetime; never joined or destroyed by panel/DllMain.
BrushLabPanelLifetime::Token binding{};
void* nativeWorker=nullptr;
bool saved=false;
BrushLabGpuPreparation::Snapshot Read() noexcept {return service?service->Get():BrushLabGpuPreparation::Snapshot{};}
const wchar_t* Text(const BrushLabGpuPreparation::Snapshot& p) noexcept {
    using Phase=BrushLabGpuPreparation::Phase;using Reason=BrushLabGpuPreparation::Reason;
    if(p.phase==Phase::Idle)return L"在绘画前准备纸纹与行缓冲；每次启动仅尝试一次。";
    if(p.phase==Phase::Running)return p.cancelled?L"已取消测试绑定；正在结束已有准备。":L"正在准备 GPU 容量，界面保持可操作。";
    if(p.tryAccepted&&p.executionReason==Reason::None&&p.comparedPixels==BrushGpuCapacityPreparation::PixelCount)
        return p.qualified?L"容量已准备，结果核对通过。":L"容量准备已完成；原测试绑定已结束。";
    return L"本次容量准备未通过；保持现有绘画和回退路径。";
}
void Write(FILE* f) noexcept {
    const auto p=Read();
    fprintf(f,"\"gpu_preparation\":{\"phase\":%u,\"reason\":%u,\"execution_reason\":%u,\"generation\":%llu,\"cancelled\":%s,\"qualified\":%s,\"try_returned\":%s,\"try_accepted\":%s,\"try_last_error\":%lu,\"compared_pixels\":%llu,\"worker\":%llu,\"host_publication\":false,\"preparation_budget_us\":5000000,\"drawing_budget_unchanged_us\":750},",
        unsigned(p.phase),unsigned(p.reason),unsigned(p.executionReason),p.generation,p.cancelled?"true":"false",p.qualified?"true":"false",
        p.tryReturned?"true":"false",p.tryAccepted?"true":"false",p.tryLastError,p.comparedPixels,reinterpret_cast<uint64_t>(nativeWorker));
}
void CopyStatus(Snapshot& target) noexcept {
    const auto p=Read();target.gpuPreparationPhase=unsigned(p.phase);target.gpuPreparationQualified=p.qualified;
    swprintf_s(target.gpuPreparationStatus,L"%s",Text(p));
    if(saved||!service||p.phase==BrushLabGpuPreparation::Phase::Idle||p.phase==BrushLabGpuPreparation::Phase::Running||!outputDirectory[0])return;
    // Historical completion evidence, never a credential for a later SDK/Ready.
    LARGE_INTEGER qpc{};QueryPerformanceCounter(&qpc);
    wchar_t path[1300]{};swprintf_s(path,L"%s\\gpu-preparation-%lu-%llu-%llu.json",outputDirectory,GetCurrentProcessId(),binding.creation,p.generation);
    FILE* f=nullptr;if(_wfopen_s(&f,path,L"wb")||!f)return;
    fprintf(f,"{\"pid\":%lu,\"creation_filetime\":\"%llu\",\"scope\":\"synthetic owned capacity request; no drawing publication\",\"completion_snapshot\":true,\"live_credential\":false,\"snapshot_qpc\":%llu,\"panel_epoch\":%llu,\"root_epoch\":%llu,",GetCurrentProcessId(),binding.creation,static_cast<uint64_t>(qpc.QuadPart),binding.panelEpoch,binding.rootEpoch);
    Write(f);fprintf(f,"\"rows\":256,\"paper_elements\":65536,\"pixels\":16384}\n");
    const bool okay=!ferror(f)&&fflush(f)==0;const int closed=fclose(f);saved=okay&&closed==0;
}
}
