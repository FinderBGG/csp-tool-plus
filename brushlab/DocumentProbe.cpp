#include "DocumentProbe.h"
#include <atomic>
#include <charconv>
#include <cstdio>
#include <cstring>
#include <cwchar>
#include <limits>
#include <string>
#include <utility>

namespace BrushLabDocumentProbe {
namespace {
using namespace BrushLabNativeDocuments;
struct KeepError { DWORD value=GetLastError();~KeepError(){SetLastError(value);} };
enum class Phase : unsigned { Idle, Complete, CaptureFailed, ValidateFailed,
    CleanupFailed, WriteFailed, WrongOwner, PinFailed, IdentityFailed,
    AccessFailed, InvalidArguments, Stopped };
// Stable module-lifetime storage. The module is pinned before native ownership
// is acquired. No shutdown/SDK callback deletes this pool or guesses how to
// release quarantined ownership. OwnerRefs' destructor makes no native calls.
OwnerRefs references;
std::atomic_flag running=ATOMIC_FLAG_INIT;
std::atomic<DWORD> owner{0};
std::atomic<Phase> phase{Phase::Idle};
std::atomic<bool> stopped{false},inProgress{false};
uint64_t epoch=0,fileSerial=0;
struct EndRun {~EndRun(){inProgress.store(false,std::memory_order_release);running.clear(std::memory_order_release);}};
uint64_t Clock() noexcept {LARGE_INTEGER q{};return QueryPerformanceCounter(&q)&&q.QuadPart>0?uint64_t(q.QuadPart):0;}
uint64_t Creation() noexcept {
    FILETIME c{},e{},k{},u{};
    return GetProcessTimes(GetCurrentProcess(),&c,&e,&k,&u)?(uint64_t(c.dwHighDateTime)<<32)|c.dwLowDateTime:0;
}
bool Empty(const RefStats& s) noexcept {return !s.live&&!s.queued&&!s.quarantined;}
struct AccessCounter {
    ReaderAccess original{};uint64_t reads{},observes{};size_t next{},count{};
    bool observeSucceeded{};std::array<ReadObservation,ReadTailCapacity> tail{};
    static bool Read(void* context,uintptr_t address,void* output,size_t size) noexcept {
        auto& self=*static_cast<AccessCounter*>(context);
        const bool ok=self.original.read&&self.original.read(self.original.context,address,output,size);
        ++self.reads;self.tail[self.next]={address,size,ok};self.next=(self.next+1)%ReadTailCapacity;
        if(self.count<ReadTailCapacity)++self.count;return ok;
    }
    static bool Observe(void* context,uintptr_t root,RootObservation& output) noexcept {
        auto& self=*static_cast<AccessCounter*>(context);++self.observes;
        self.observeSucceeded=self.original.observe&&self.original.observe(self.original.context,root,output);
        return self.observeSucceeded;
    }
    ReaderAccess Access() noexcept {return {this,original.base,original.imageSize,Read,Observe};}
    void CopyTo(Report& report) const noexcept {
        report.readCalls=reads;report.observeCalls=observes;report.lastObserveSucceeded=observeSucceeded;report.readTailCount=count;
        const size_t first=count==ReadTailCapacity?next:0;
        for(size_t n=0;n<count;++n)report.readTail[n]=tail[(first+n)%ReadTailCapacity];
    }
};
bool Digest(const char* input,char (&output)[65]) noexcept {
    if(!input)return false;
    for(size_t n=0;n<64;++n){const char c=input[n];
        if(!((c>='0'&&c<='9')||(c>='a'&&c<='f')||(c>='A'&&c<='F')))return false;
        output[n]=c;
    }
    output[64]=0;return input[64]==0;
}
const char* ReadName(ReadResult r) noexcept {
    switch(r){
    case ReadResult::Ok:return "ok";case ReadResult::Busy:return "busy";
    case ReadResult::WrongOwner:return "wrong_owner";case ReadResult::Root:return "root";
    case ReadResult::Range:return "range";case ReadResult::Memory:return "memory";
    case ReadResult::Type:return "type";case ReadResult::Structure:return "structure";
    case ReadResult::Capacity:return "capacity";case ReadResult::Ownership:return "ownership";
    case ReadResult::Changed:return "changed";case ReadResult::Unsupported:return "unsupported";
    case ReadResult::Ambiguous:return "ambiguous";case ReadResult::Inactive:return "inactive";
    }return "unknown";
}
const char* ResultName(Result r) noexcept {
    switch(r){
    case Result::Ok:return "ok";case Result::Empty:return "empty";case Result::WrongThread:return "wrong_thread";
    case Result::Closed:return "closed";case Result::Invalidated:return "invalidated";case Result::Busy:return "busy";
    case Result::BadAnchor:return "bad_anchor";case Result::BadParent:return "bad_parent";case Result::BadSlot:return "bad_slot";
    case Result::OutputNotEmpty:return "output_not_empty";case Result::Capacity:return "capacity";
    case Result::NativeFault:return "native_fault";case Result::NativeContract:return "native_contract";
    case Result::Deferred:return "deferred";case Result::Quarantined:return "quarantined";
    case Result::Outstanding:return "outstanding";case Result::ProfileMismatch:return "profile_mismatch";
    }return "unknown";
}
const char* GeometryName(GeometryState state) noexcept {
    switch(state){
    case GeometryState::Available:return "available";
    case GeometryState::Empty:return "empty";
    case GeometryState::Clipped:return "clipped";
    case GeometryState::Malformed:return "malformed";
    case GeometryState::Unknown:return "unknown";
    }return "unknown";
}
struct Json {
    std::string data;
    void Key(const char* name){data+='"';data+=name;data+="\":";}
    void U(const char* name,uint64_t value){Key(name);data+=std::to_string(value);}
    void I(const char* name,int64_t value){Key(name);data+=std::to_string(value);}
    void B(const char* name,bool value){Key(name);data+=value?"true":"false";}
    void D(const char* name,double value,bool available){Key(name);if(!available){data+="null";return;}
        char buffer[64]{};const auto converted=std::to_chars(buffer,buffer+sizeof buffer,value,std::chars_format::general,17);
        if(converted.ec!=std::errc{}){data+="null";return;}data.append(buffer,converted.ptr);}
    // Only constant enum labels and validated hex digests are passed to Text.
    void Text(const char* name,const char* value){Key(name);data+='"';data+=value;data+='"';}
    void Comma(){data+=',';}
    void PairValue(const char* name,Pair pair){Key(name);data+="{";U("object",pair.object);Comma();U("control",pair.control);data+='}';}
    void BoxValue(const char* name,Box box){Key(name);data+='[';data+=std::to_string(box.left);Comma();
        data+=std::to_string(box.top);Comma();data+=std::to_string(box.right);Comma();data+=std::to_string(box.bottom);data+=']';}
    void ScreenValue(const char* name,Box box,GeometryState state){
        if(state==GeometryState::Available)BoxValue(name,box);
        else {Key(name);data+="null";}
    }
    void Stats(const char* name,const RefStats& s){Key(name);data+="{";U("acquisitions",s.acquisitions);Comma();
        U("releases",s.releases);Comma();U("live",s.live);Comma();U("queued",s.queued);Comma();
        U("quarantined",s.quarantined);Comma();U("last_fault",s.lastFault);data+='}';}
    void Metrics(const ViewMetrics& v){Key("view_metrics");data+='{';
        Text("state",v.state==ViewMetricsState::Available?"available":v.state==ViewMetricsState::Changed?"changed":"unavailable");Comma();
        const char* issue="not_attempted";
        switch(v.issue){case ViewMetricsIssue::NotAttempted:break;case ViewMetricsIssue::None:issue="none";break;
        case ViewMetricsIssue::KeyUninitialized:issue="key_uninitialized";break;case ViewMetricsIssue::MissingKey:issue="missing_key";break;
        case ViewMetricsIssue::InvalidValue:issue="invalid_value";break;case ViewMetricsIssue::ReadFailure:issue="read_failure";break;
        case ViewMetricsIssue::MappingChanged:issue="mapping_changed";break;case ViewMetricsIssue::ClockUnavailable:issue="clock_unavailable";break;}
        Text("issue",issue);Comma();Text("read_result",ReadName(v.detail));Comma();Text("semantic_validation","static_only");Comma();
        D("zoom_percent",v.zoomPercent,v.state==ViewMetricsState::Available);Comma();
        D("rotation_raw",v.rotationRaw,v.state==ViewMetricsState::Available);Comma();
        U("hwnd",v.hwnd);Comma();U("tab_key",v.tabKey);Comma();PairValue("canvas_view",v.canvasView);Comma();
        PairValue("canvas",v.canvas);Comma();PairValue("project",v.project);Comma();
        U("began_qpc",v.beganQpc);Comma();U("copied_qpc",v.copiedQpc);Comma();U("verified_qpc",v.verifiedQpc);data+='}';}
};
const char* ListStatusName(DocumentListStatus status) noexcept {
    switch(status){
        case DocumentListStatus::WithinLimit:return "within_limit";
        case DocumentListStatus::BoundedSpare:return "bounded_spare";
        case DocumentListStatus::EmptyLayout:return "null_layout";
        case DocumentListStatus::Order:return "order";
        case DocumentListStatus::Alignment:return "alignment";
        case DocumentListStatus::TooManyDocuments:return "too_many_documents";
        case DocumentListStatus::ExcessReservation:return "excess_reservation";
        case DocumentListStatus::WindowCount:return "window_count";
        default:return "unseen";
    }
}
void WriteList(Json& j,const char* label,const DocumentListObservation& v){
    j.Key(label);j.data+='{';j.U("inspected",v.inspected);j.Comma();
    j.U("accepted_with_spare",v.acceptedWithSpare);j.Comma();
    j.Text("last_result",ListStatusName(v.last.status));j.Comma();
    j.U("used",v.last.used);j.Comma();j.U("reserved",v.last.reserved);j.data+='}';
}
std::string Serialize(const HostImage& host,const char* dll,uint64_t runEpoch,
                      AccessResult access,Result init,bool initialized,const Report& r){
    Json j;j.data.reserve(32768);j.data='{';j.U("schema",2);j.Comma();j.Text("operation","one_owner_capture_validate_clear");j.Comma();
    j.B("selection_attempted",false);j.Comma();j.B("input_changed",false);j.Comma();j.B("hooks_installed_by_probe",false);j.Comma();
    j.B("pixel_submission_asserted",false);j.Comma();j.U("pid",r.process);j.Comma();j.U("owner",r.owner);j.Comma();
    j.U("creation",r.creation);j.Comma();j.U("root",r.root);j.Comma();j.U("backend",r.backend);j.Comma();
    j.U("epoch",runEpoch);j.Comma();j.U("module_base",host.base);j.Comma();j.U("module_size",host.mappedSize);j.Comma();
    char hostSha[65]{};constexpr char hex[]="0123456789abcdef";
    for(size_t n=0;n<32;++n){hostSha[n*2]=hex[host.actualFileSha256[n]>>4];hostSha[n*2+1]=hex[host.actualFileSha256[n]&15];}
    j.Text("actual_exe_sha256",hostSha);j.Comma();j.Text("actual_dll_sha256",dll);j.Comma();
    j.U("access_initialize",static_cast<unsigned>(access));j.Comma();j.Text("refs_initialize",ResultName(init));j.Comma();
    j.B("refs_initialized",initialized);j.Comma();j.B("capture_attempted",r.captureAttempted);j.Comma();
    j.Text("capture_result",ReadName(r.capture));j.Comma();
    WriteList(j,"document_list",r.documentLists.records);j.Comma();
    WriteList(j,"tab_list",r.documentLists.tabs);j.Comma();j.B("validate_attempted",r.validateAttempted);j.Comma();
    j.Text("validate_result",ReadName(r.validate));j.Comma();j.B("values_copied",r.valuesCopied);j.Comma();
    j.B("clear_attempted",r.clearAttempted);j.Comma();j.Text("invalidate_result",ResultName(r.invalidate));j.Comma();
    j.Text("drain_result",ResultName(r.drain));j.Comma();j.Text("close_result",ResultName(r.close));j.Comma();
    j.B("cleanup_complete",r.cleanupComplete);j.Comma();j.B("retain_domain",r.retainDomain);j.Comma();
    j.U("capture_began_qpc",r.beganQpc);j.Comma();j.U("capture_returned_qpc",r.captureReturnedQpc);j.Comma();
    j.U("validate_returned_qpc",r.validateReturnedQpc);j.Comma();j.U("clear_returned_qpc",r.clearReturnedQpc);j.Comma();
    j.U("ended_qpc",r.endedQpc);j.Comma();j.U("root_observed_qpc",r.observedQpc);j.Comma();
    j.U("count",r.count);j.Comma();j.I("active",r.active<r.count?static_cast<int64_t>(r.active):-1);j.Comma();
    j.U("bytes_read",r.bytesRead);j.Comma();j.U("views_read",r.viewsRead);j.Comma();
    j.Key("view_metrics_observation");j.data+='{';j.U("schema",1);j.Comma();j.B("attempted",r.viewMetrics.attempted);j.Comma();
    j.Text("mapping_result",ReadName(r.viewMetrics.mapping));j.Comma();j.Text("semantic_validation","static_only");j.Comma();
    j.U("count",r.viewMetrics.count);j.Comma();j.U("began_qpc",r.viewMetrics.beganQpc);j.Comma();
    j.U("ended_qpc",r.viewMetrics.endedQpc);j.Comma();j.U("qpc_frequency",r.viewMetrics.qpcFrequency);j.data+='}';j.Comma();
    j.U("selected_canvas",r.selectedCanvas);j.Comma();j.U("selected_project",r.selectedProject);j.Comma();
    j.PairValue("window",r.window);j.Comma();j.PairValue("sash",r.sash);j.Comma();j.BoxValue("root_screen",r.screen);j.Comma();
    j.BoxValue("root_client",r.client);j.Comma();j.I("client_screen_x",r.clientScreenX);j.Comma();j.I("client_screen_y",r.clientScreenY);j.Comma();
    j.Stats("refs_before",r.before);j.Comma();j.Stats("refs_after_capture",r.afterCapture);j.Comma();
    j.Stats("refs_before_clear",r.beforeClear);j.Comma();j.Stats("refs_after_clear",r.afterClear);j.Comma();
    j.Stats("refs_after_cleanup",r.afterCleanup);j.Comma();
    j.U("read_calls",r.readCalls);j.Comma();j.U("observe_calls",r.observeCalls);j.Comma();
    j.B("last_observe_succeeded",r.lastObserveSucceeded);j.Comma();j.Key("read_tail");j.data+='[';
    for(size_t n=0;n<r.readTailCount&&n<ReadTailCapacity;++n){if(n)j.Comma();const auto& entry=r.readTail[n];j.data+='{';
        j.U("address",entry.address);j.Comma();j.U("size",entry.bytes);j.Comma();j.B("succeeded",entry.succeeded);j.data+='}';}
    j.data+=']';j.Comma();j.Key("documents");j.data+='[';
    if(r.valuesCopied)for(size_t n=0;n<r.count&&n<MaxDocuments;++n){if(n)j.Comma();const auto& d=r.documents[n];j.data+='{';
        j.U("index",n);j.Comma();j.U("tab_key",d.tabKey);j.Comma();j.U("instance_id",d.instanceId);j.Comma();j.U("factory_id",d.factoryId);j.Comma();
        j.U("hwnd",d.hwnd);j.Comma();j.U("container",d.container);j.Comma();j.U("tabbar",d.tabbar);j.Comma();
        j.U("registry_node",d.registryNode);j.Comma();j.U("weak_canvas_slot",d.weakCanvasSlot);j.Comma();
        j.PairValue("item",d.item);j.Comma();j.PairValue("work_view",d.workView);j.Comma();j.PairValue("canvas_view",d.canvasView);j.Comma();
        j.PairValue("canvas",d.canvas);j.Comma();j.PairValue("project",d.project);j.Comma();j.PairValue("root_layer",d.rootLayer);j.Comma();
        j.PairValue("selected_layer",d.selectedLayer);j.Comma();j.PairValue("ux_adaptor",d.uxAdaptor);j.Comma();j.PairValue("ux_root",d.uxRoot);j.Comma();
        j.PairValue("surface",d.surface);j.Comma();
        j.Text("tab_geometry",GeometryName(d.tabGeometry));j.Comma();
        j.Text("close_geometry",GeometryName(d.closeGeometry));j.Comma();
        j.B("tab_hit_eligible",d.tabHitEligible);j.Comma();
        j.BoxValue("tab_local",d.tabLocal);j.Comma();j.BoxValue("close_local",d.closeLocal);j.Comma();
        j.ScreenValue("tab_screen",d.tabScreen,d.tabGeometry);j.Comma();
        j.ScreenValue("close_screen",d.closeScreen,d.closeGeometry);j.Comma();j.Metrics(r.viewMetrics.documents[n]);j.data+='}';
    }
    j.data+="]}\n";return std::move(j.data);
}
bool WriteNew(const wchar_t* directory,const std::string& data,const Report& r,uint64_t runEpoch) noexcept {
    if(data.empty()||data.size()>MAXDWORD)return false;
    std::wstring path;
    HANDLE file=INVALID_HANDLE_VALUE;
    try{
        path.reserve(std::wcslen(directory)+128);
        for(unsigned attempt=0;attempt<8;++attempt){
            if(fileSerial==UINT64_MAX)return false;
            wchar_t suffix[128]{};
            if(swprintf_s(suffix,L"\\document-probe-%lu-%llu-%llu-%llu-%llu.json",r.process,r.creation,
                          runEpoch,r.beganQpc,++fileSerial)<0)return false;
            path.assign(directory);path.append(suffix);
            file=CreateFileW(path.c_str(),GENERIC_WRITE,FILE_SHARE_READ,nullptr,CREATE_NEW,FILE_ATTRIBUTE_NORMAL,nullptr);
            if(file!=INVALID_HANDLE_VALUE)break;
            if(GetLastError()!=ERROR_FILE_EXISTS&&GetLastError()!=ERROR_ALREADY_EXISTS)return false;
        }
    }catch(...){return false;}
    if(file==INVALID_HANDLE_VALUE)return false;
    DWORD written=0;const bool wrote=WriteFile(file,data.data(),static_cast<DWORD>(data.size()),&written,nullptr)!=FALSE&&written==data.size();
    const bool flushed=wrote&&FlushFileBuffers(file)!=FALSE;const bool closed=CloseHandle(file)!=FALSE;
    // A partial/failed new file is retained, never replaced with a fake success.
    return wrote&&flushed&&closed;
}
}

bool detail::Execute(OwnerRefs& refs,Reader& reader,uintptr_t root,Report& out) noexcept {
    KeepError error;out={};out.root=root;out.process=GetCurrentProcessId();out.owner=GetCurrentThreadId();
    out.creation=Creation();out.beganQpc=Clock();out.before=refs.Stats();
    Snapshot snapshot;
    out.captureAttempted=true;out.capture=reader.Capture(root,snapshot,&out.documentLists);out.captureReturnedQpc=Clock();out.afterCapture=refs.Stats();
    if(out.capture==ReadResult::Ok){
        out.validateAttempted=true;out.validate=reader.Validate(snapshot);out.validateReturnedQpc=Clock();
        if(out.validate==ReadResult::Ok){reader.ReadViewMetrics(snapshot,out.viewMetrics);
            // A failed metrics value is not a failed document identity. An
            // actual existing mapping guard failure remains a failure.
            out.validate=out.viewMetrics.mapping;out.validateReturnedQpc=Clock();}
        out.count=snapshot.documents.size();out.active=snapshot.active;out.bytesRead=snapshot.bytesRead;out.viewsRead=snapshot.viewsRead;
        if(out.count<=MaxDocuments){
            out.root=snapshot.root.root;out.backend=snapshot.root.backend;out.process=snapshot.root.process;out.owner=snapshot.root.owner;
            out.creation=snapshot.root.creation;out.observedQpc=snapshot.root.observedQpc;out.screen=snapshot.root.screen;out.client=snapshot.root.client;
            out.clientScreenX=snapshot.root.clientScreenX;out.clientScreenY=snapshot.root.clientScreenY;
            out.window=snapshot.window;out.sash=snapshot.sash;out.selectedCanvas=snapshot.selectedCanvas;out.selectedProject=snapshot.selectedProject;
            for(size_t n=0;n<out.count;++n)out.documents[n]=snapshot.documents[n];
            out.valuesCopied=true; // Captured values may be invalidated; result is separate.
        }
    }
    out.beforeClear=refs.Stats();out.clearAttempted=true;snapshot.Clear();out.clearReturnedQpc=Clock();out.afterClear=refs.Stats();
    out.invalidate=refs.Invalidate();out.drain=refs.Drain();out.close=refs.Close();out.afterCleanup=refs.Stats();out.endedQpc=Clock();
    out.cleanupComplete=out.invalidate==Result::Ok&&out.drain==Result::Ok&&out.close==Result::Ok&&Empty(out.afterCleanup);
    out.retainDomain=!out.cleanupComplete;
    return out.capture==ReadResult::Ok&&out.validateAttempted&&out.validate==ReadResult::Ok&&out.valuesCopied&&out.cleanupComplete;
}

bool Run(const HostImage& host,HWND root,const wchar_t* directory,const char* actualDllSha) noexcept {
    KeepError error;
    if(running.test_and_set(std::memory_order_acquire))return false;
    EndRun ending;inProgress.store(true,std::memory_order_release);
    if(stopped.load(std::memory_order_acquire)){phase=Phase::Stopped;return false;}
    char dll[65]{};size_t directoryLength=0;
    if(directory)while(directoryLength<32000&&directory[directoryLength])++directoryLength;
    if(!directoryLength||directoryLength==32000||!Digest(actualDllSha,dll)){phase=Phase::InvalidArguments;return false;}
    DWORD pid=0;const DWORD thread=GetCurrentThreadId();
    if(!root||GetWindowThreadProcessId(root,&pid)!=thread||pid!=GetCurrentProcessId()||GetAncestor(root,GA_ROOT)!=root){
        phase=Phase::WrongOwner;return false;}
    DWORD expected=0;if(!owner.compare_exchange_strong(expected,thread)&&expected!=thread){phase=Phase::WrongOwner;return false;}
    HMODULE self=nullptr;
    if(!GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS|GET_MODULE_HANDLE_EX_FLAG_PIN,
                         reinterpret_cast<LPCWSTR>(&Run),&self)){phase=Phase::PinFailed;return false;}
    if(epoch==UINT64_MAX){stopped=true;phase=Phase::Stopped;return false;}
    const uint64_t runEpoch=++epoch;
    Report report{};report.root=reinterpret_cast<uintptr_t>(root);report.process=pid;report.owner=thread;
    report.creation=Creation();report.beganQpc=Clock();report.before=references.Stats();
    NativeDocumentAccess access;
    const auto accessResult=access.Initialize(host,root);
    Result initialized=Result::Closed;bool executed=false,ok=false;
    if(accessResult==AccessResult::Ok){
        initialized=references.InitializeHost(host,thread,runEpoch);
        if(initialized==Result::Ok){
            AccessCounter counter{};counter.original=access.Access();Reader reader(references,counter.Access());executed=true;
            ok=detail::Execute(references,reader,reinterpret_cast<uintptr_t>(root),report);counter.CopyTo(report);
        }
    }
    access.Invalidate();
    if(!executed){report.afterCleanup=references.Stats();report.endedQpc=Clock();
        report.retainDomain=!Empty(report.afterCleanup)||initialized==Result::Outstanding||initialized==Result::Quarantined||initialized==Result::Busy;}
    if(report.retainDomain)stopped.store(true,std::memory_order_release);
    bool saved=false;
    try{saved=WriteNew(directory,Serialize(host,dll,runEpoch,accessResult,initialized,executed,report),report,runEpoch);}catch(...){saved=false;}
    if(!saved){phase=Phase::WriteFailed;return false;}
    if(report.retainDomain){phase=Phase::CleanupFailed;return false;}
    if(accessResult!=AccessResult::Ok){phase=Phase::AccessFailed;return false;}
    if(initialized!=Result::Ok){phase=Phase::IdentityFailed;return false;}
    if(report.capture!=ReadResult::Ok){phase=Phase::CaptureFailed;return false;}
    if(report.validate!=ReadResult::Ok||!report.valuesCopied){phase=Phase::ValidateFailed;return false;}
    phase=Phase::Complete;return ok;
}
void StatusText(wchar_t* text,size_t capacity) noexcept {
    KeepError error;if(!text||!capacity)return;
    const wchar_t* message=L"文档映射诊断：尚未运行。";
    if(inProgress.load(std::memory_order_acquire))message=L"正在核对文档映射并清理临时引用。";
    else switch(phase.load(std::memory_order_acquire)){
    case Phase::Idle:break;
    case Phase::Complete:message=L"文档映射核对完成，临时引用已清理，独立记录已保存；未切换文档。";break;
    case Phase::CaptureFailed:message=L"未能取得文档映射，临时引用已清理；失败记录已保存。";break;
    case Phase::ValidateFailed:message=L"文档映射复核未通过，临时引用已清理；失败记录已保存。";break;
    case Phase::CleanupFailed:message=L"原生引用清理未确认，已保留引用域并停用后续诊断；记录已保存。";break;
    case Phase::WriteFailed:message=stopped.load()?L"诊断文件写入失败；引用域未确认清理，已保留并停用后续诊断。":L"诊断文件写入失败；与映射核对结果分开记录，不能视为保存完成。";break;
    case Phase::WrongOwner:message=L"窗口或线程身份不符，未开始文档映射诊断。";break;
    case Phase::PinFailed:message=L"无法固定诊断模块寿命，未取得原生引用。";break;
    case Phase::IdentityFailed:message=L"原生引用身份检查未通过，独立失败记录已保存。";break;
    case Phase::AccessFailed:message=L"宿主窗口或读取范围检查未通过，独立失败记录已保存。";break;
    case Phase::InvalidArguments:message=L"诊断路径或实际 DLL 哈希无效，未开始诊断。";break;
    case Phase::Stopped:message=L"引用域存在未结清故障，本进程不再执行文档映射诊断。";break;
    }
    wcsncpy_s(text,capacity,message,_TRUNCATE);
}
}
