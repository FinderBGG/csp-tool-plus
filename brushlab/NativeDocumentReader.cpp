#include "NativeDocumentReader.h"
#include "BrushHostProfileV2.h"
#include <algorithm>
#include <cmath>
#include <cstring>
#include <limits>
#include <unordered_set>
#include <unordered_map>

namespace BrushLabNativeDocuments {
namespace {
constexpr size_t MaxViews=4096,MaxDocs=32,MaxChildren=256,MaxDepth=64,MaxWatches=32768,MaxBytes=4*1024*1024,MaxRefs=640;
inline const auto& DocProf() noexcept { return BrushLabProfileV2::Active().document; }
uint64_t MetricsClock() noexcept {LARGE_INTEGER q{};return QueryPerformanceCounter(&q)&&q.QuadPart>0?uint64_t(q.QuadPart):0;}
bool Same(Pair a,Pair b) noexcept{return a.object==b.object&&a.control==b.control;}
bool Same(Box a,Box b) noexcept{return a.left==b.left&&a.top==b.top&&a.right==b.right&&a.bottom==b.bottom;}
bool Has(Box b,int32_t x,int32_t y) noexcept{return x>=b.left&&x<b.right&&y>=b.top&&y<b.bottom;}
bool Nonempty(Box b) noexcept{return b.left<b.right&&b.top<b.bottom;}
Box Intersect(Box a,Box b) noexcept{return {std::max(a.left,b.left),std::max(a.top,b.top),std::min(a.right,b.right),std::min(a.bottom,b.bottom)};}
bool SameRoot(const RootObservation& a,const RootObservation& b) noexcept{
    if(a.root!=b.root||a.backend!=b.backend||a.process!=b.process||a.owner!=b.owner||a.creation!=b.creation||
       !Same(a.screen,b.screen)||!Same(a.client,b.client)||a.clientScreenX!=b.clientScreenX||a.clientScreenY!=b.clientScreenY||
       a.canvases.size()!=b.canvases.size())return false;
    for(const auto& w:a.canvases){const auto i=std::find_if(b.canvases.begin(),b.canvases.end(),[&](const auto& v){return v.hwnd==w.hwnd;});
        if(i==b.canvases.end()||!Same(w.screen,i->screen)||w.visible!=i->visible)return false;}
    return true;
}
struct Link{uintptr_t next{},previous{};Pair child{};};
struct Vector{uintptr_t first{},last{},capacity{};};
struct Record{uint32_t key{},unused{};Pair view{},auxiliary{};Box box{};uint32_t flags[2]{};};
static_assert(sizeof(Link)==32&&sizeof(Vector)==24&&sizeof(Record)==64);
}
void Snapshot::Clear() noexcept{
    // Native release can reenter owner code. Detach before the first callback
    // so a recursive Clear never invalidates our release iteration or observes
    // an apparently usable snapshot halfway through destruction.
    auto releasing=std::move(held_);held_.clear();
    valid=false;documents.clear();watches_.clear();
    root={};window={};sash={};active=SIZE_MAX;selectedCanvas=selectedProject=0;bytesRead=viewsRead=0;
    for(auto i=releasing.rbegin();i!=releasing.rend();++i)i->Reset();
}
Snapshot::Snapshot(Snapshot&& other) noexcept{*this=std::move(other);}
Snapshot& Snapshot::operator=(Snapshot&& other) noexcept{
    if(this==&other)return *this;
    Clear();held_=std::move(other.held_);watches_=std::move(other.watches_);
    root=std::move(other.root);window=other.window;sash=other.sash;
    documents=std::move(other.documents);active=other.active;
    selectedCanvas=other.selectedCanvas;selectedProject=other.selectedProject;
    bytesRead=other.bytesRead;viewsRead=other.viewsRead;valid=other.valid;
    other.valid=false;other.window={};other.sash={};other.active=SIZE_MAX;
    other.selectedCanvas=other.selectedProject=0;other.bytesRead=other.viewsRead=0;
    return *this;
}
class ReaderState {
    OwnerRefs& refs;const ReaderAccess& a;Snapshot& s;
    DocumentListObservations* lists;
    std::unordered_set<uintptr_t> visited;
    std::unordered_map<uintptr_t,size_t> watched;
    size_t bytes{};
    [[noreturn]] static void Fail(ReadResult r){throw r;}
    static void Need(bool b,ReadResult r){if(!b)Fail(r);}
    uintptr_t Add(uintptr_t p,size_t n){Need(p>=0x10000&&p<=std::numeric_limits<uintptr_t>::max()-n,ReadResult::Range);return p+n;}
    bool Image(uintptr_t p,size_t n)const noexcept{return p>=a.base&&n<=a.imageSize&&p-a.base<=a.imageSize-n;}
    void Read(uintptr_t p,void* out,size_t n){
        Add(p,n);Need(n&&n<=256&&bytes<=MaxBytes-n,ReadResult::Capacity);bytes+=n;
        Need(a.read&&a.read(a.context,p,out,n),ReadResult::Memory);
    }
    template<class T>T R(uintptr_t p){T v{};Read(p,&v,sizeof v);return v;}
    template<class T>T W(uintptr_t p){
        static_assert(sizeof(T)<=64);T value=R<T>(p);const auto it=watched.find(p);
        if(it!=watched.end()){
            auto& old=s.watches_[it->second];Need(old.size==sizeof(T)&&std::memcmp(old.bytes.data(),&value,sizeof value)==0,ReadResult::Changed);
        }else{
            Need(s.watches_.size()<MaxWatches,ReadResult::Capacity);Snapshot::Watch w{};w.address=p;w.size=sizeof(T);
            std::memcpy(w.bytes.data(),&value,sizeof value);watched.emplace(p,s.watches_.size());s.watches_.push_back(w);
        }
        return value;
    }
    uintptr_t VT(uintptr_t p){const auto v=W<uintptr_t>(p);Need(Image(v,8),ReadResult::Type);return v-a.base;}
    void Type(uintptr_t p,uintptr_t rva){Need(VT(p)==rva,ReadResult::Type);}
    bool View(uintptr_t p){
        const auto table=R<uintptr_t>(p);if(!Image(table,8)||!Image(table-8,8))return false;
        const auto col=R<uintptr_t>(table-8);if(!Image(col,24))return false;
        const auto fields=R<std::array<uint32_t,6>>(col);
        if(fields[0]!=1||fields[1]!=0||fields[5]!=col-a.base)return false;
        const auto chd=Add(a.base,fields[4]);if(!Image(chd,16))return false;
        const auto hierarchy=R<std::array<uint32_t,4>>(chd);if(!hierarchy[2]||hierarchy[2]>128)return false;
        const auto array=Add(a.base,hierarchy[3]);if(!Image(array,size_t(hierarchy[2])*4))return false;
        for(uint32_t n=0;n<hierarchy[2];++n){const auto descriptor=Add(a.base,R<uint32_t>(array+n*4));
            if(!Image(descriptor,4))return false;if(R<uint32_t>(descriptor)==DocProf().PWViewTypeDescriptor)return true;}
        return false;
    }
    size_t Keep(Ref&& ref){
        const auto value=ref.Get();Need(value.object&&value.control,ReadResult::Ownership);
        for(size_t i=0;i<s.held_.size();++i)if(Same(s.held_[i].Get(),value)){ref.Reset();return i;}
        Need(s.held_.size()<MaxRefs,ReadResult::Capacity);s.held_.push_back(std::move(ref));return s.held_.size()-1;
    }
    Ref Hold(const Ref& parent,uintptr_t slot,bool weak=false,bool optional=false){
        const auto expected=W<Pair>(slot);Ref ref;
        if(!expected.object&&!expected.control&&optional)return ref;
        Need(expected.object&&expected.control,ReadResult::Ownership);
        const auto result=weak?refs.LockHeld(parent,reinterpret_cast<const Pair*>(slot),ref):refs.CopyHeld(parent,reinterpret_cast<const Pair*>(slot),ref);
        Need(result==Result::Ok&&Same(ref.Get(),expected),ReadResult::Ownership);
        Need(Same(R<Pair>(slot),expected),ReadResult::Changed);return ref;
    }
    template<class Visit>void Children(const Ref& parent,Visit visit){
        const auto at=parent.Get().object;Need(at&&View(at),ReadResult::Type);
        const auto head=W<uintptr_t>(Add(at,0x38)),count=W<uint64_t>(Add(at,0x40));
        Need(head&&count<=MaxChildren,ReadResult::Capacity);auto node=W<uintptr_t>(head),previous=head;
        std::unordered_set<uintptr_t> seen;
        for(size_t n=0;n<count;++n){
            Need(node&&node!=head&&seen.insert(node).second,ReadResult::Structure);
            const auto link=W<Link>(node);Need(link.previous==previous,ReadResult::Structure);
            auto child=Hold(parent,Add(node,16));
            Need(Same(W<Pair>(Add(child.Get().object,0x28)),parent.Get()),ReadResult::Structure);
            visit(child);previous=node;node=link.next;
        }
        Need(node==head&&W<uintptr_t>(Add(head,8))==previous,ReadResult::Structure);
    }
    Vector Vec(uintptr_t slot,size_t stride,size_t maximum,DocumentListKind kind){
        const auto v=W<Vector>(slot);
        const auto size=CheckDocumentList(v.first,v.last,v.capacity,stride,maximum,s.root.canvases.size());
        if(lists){
            auto& observation=kind==DocumentListKind::Records?lists->records:lists->tabs;
            observation.Observe(size);
        }
        Need(size.status!=DocumentListStatus::EmptyLayout,ReadResult::Structure);
        Need(size.Accepted(),ReadResult::Capacity);
        return v;
    }
    void PropertyTable(uintptr_t at,uintptr_t prop){
        const auto table=W<uintptr_t>(Add(prop,0x50));
        if(table){
            const auto& d=DocProf();
            Need(table==a.base+d.PropertyTableVtable&&R<uintptr_t>(table+8)==a.base+d.PropertyTableFunc1&&
                 W<uintptr_t>(prop+0x58)==a.base+d.PropertyTableFunc2&&W<int32_t>(prop+0x60)==0&&
                 W<uintptr_t>(prop+0x70)==at&&R<uintptr_t>(a.base+VT(at)+0x288)==a.base+d.ViewSlot288Func,ReadResult::Unsupported);
        }
    }
    size_t Property(const Ref& view){
        const auto at=view.Get().object;auto vault=Hold(view,Add(at,0x1b0));
        const auto prop=vault.Get().object;Type(prop,DocProf().VaultVtable);const auto index=Keep(std::move(vault));
        PropertyTable(at,prop);return index;
    }
    template<class Visit>void PropertyEntries(uintptr_t prop,Visit visit){
        const auto head=W<uintptr_t>(prop+0x10),count=W<uint64_t>(prop+0x18);
        Need(head&&count<=256,ReadResult::Capacity);const auto root=W<uintptr_t>(head+8);
        struct Task{uintptr_t at,parent;uint64_t low,high;};std::vector<Task> pending{{root,head,0,uint64_t(UINT32_MAX)+1}};
        std::unordered_set<uintptr_t> seen;
        while(!pending.empty()){
            const auto task=pending.back();pending.pop_back();if(task.at==head)continue;
            Need(task.at&&seen.insert(task.at).second&&seen.size()<=count,ReadResult::Structure);
            // Preserve reachability, not only the matched leaf. A removed leaf
            // can remain readable after an ancestor edge changes at same count.
            W<std::array<uint8_t,48>>(task.at);
            const auto links=R<std::array<uintptr_t,3>>(task.at);const auto nil=R<uint8_t>(task.at+0x19);
            const auto key=R<uint32_t>(task.at+0x20);const auto holder=R<uintptr_t>(task.at+0x28);
            Need(!nil&&links[1]==task.parent&&key>=task.low&&uint64_t(key)<task.high,ReadResult::Structure);
            visit(task.at,key,holder);
            pending.push_back({links[2],task.at,uint64_t(key)+1,task.high});pending.push_back({links[0],task.at,task.low,key});
        }
        Need(seen.size()==count,ReadResult::Structure);
    }
    template<class Visit>size_t Properties(const Ref& view,Visit visit){
        const auto index=Property(view);PropertyEntries(s.held_[index].Get().object,visit);return index;
    }
    uint32_t Key(const Ref& item){
        const auto wanted=R<uint32_t>(a.base+DocProf().TabKeyGlobal);Need(wanted,ReadResult::Unsupported);
        unsigned found=0;uint64_t result=0;
        Properties(item,[&](uintptr_t node,uint32_t key,uintptr_t holder){if(key!=wanted)return;
            ++found;W<std::array<uint8_t,48>>(node);Type(holder,DocProf().TabKeyHolderVtable);result=W<uint64_t>(holder+8);});
        Need(found==1&&result<=UINT32_MAX,ReadResult::Structure);return static_cast<uint32_t>(result);
    }
    struct GeometryObservation {Box local{},screen{};GeometryState state{GeometryState::Unknown};};
    GeometryObservation Geometry(const Ref& view){
        struct Step{Pair pair;Box box;};std::vector<Step> steps;const Ref* current=&view;std::unordered_set<uintptr_t> seen;
        bool malformed=false,empty=false;
        for(size_t depth=0;depth<MaxDepth;++depth){
            const auto p=current->Get();Need(p.object&&seen.insert(p.object).second&&View(p.object),ReadResult::Structure);
            const auto box=W<Box>(p.object+0xb0);steps.push_back({p,box});
            malformed|=box.left>box.right||box.top>box.bottom;
            empty|=box.left==box.right||box.top==box.bottom;
            // Even unavailable geometry must retain and watch the complete
            // owner chain. Never skip a parent, type, or root consistency check.
            if(Same(p,s.sash))break;
            auto parent=Hold(*current,p.object+0x28,true);current=&s.held_[Keep(std::move(parent))];
        }
        Need(!steps.empty()&&Same(steps.back().pair,s.sash),ReadResult::Structure);
        const auto rootBox=steps.back().box;
        Need(Nonempty(rootBox)&&rootBox.left==0&&rootBox.top==0&&int64_t(rootBox.right)==int64_t(s.root.client.right)-s.root.client.left&&
             int64_t(rootBox.bottom)==int64_t(s.root.client.bottom)-s.root.client.top,ReadResult::Unsupported);
        int64_t x=s.root.clientScreenX,y=s.root.clientScreenY;
        const auto rootRight=x+rootBox.right,rootBottom=y+rootBox.bottom;
        Need(rootRight<=INT32_MAX&&rootBottom<=INT32_MAX,ReadResult::Range);
        Box clip{s.root.clientScreenX,s.root.clientScreenY,static_cast<int32_t>(rootRight),static_cast<int32_t>(rootBottom)};
        Box result=clip;
        for(auto it=steps.rbegin()+1;it!=steps.rend();++it){
            x+=it->box.left;y+=it->box.top;const int64_t right=x+int64_t(it->box.right)-it->box.left,bottom=y+int64_t(it->box.bottom)-it->box.top;
            Need(x>=INT32_MIN&&x<=INT32_MAX&&y>=INT32_MIN&&y<=INT32_MAX&&
                 right>=INT32_MIN&&right<=INT32_MAX&&bottom>=INT32_MIN&&bottom<=INT32_MAX,ReadResult::Range);
            result={static_cast<int32_t>(x),static_cast<int32_t>(y),static_cast<int32_t>(right),static_cast<int32_t>(bottom)};
            clip=Intersect(clip,result);
        }
        GeometryObservation observed;observed.local=steps.front().box;
        if(malformed)observed.state=GeometryState::Malformed;
        else if(empty)observed.state=GeometryState::Empty;
        else if(!Nonempty(clip))observed.state=GeometryState::Clipped;
        else {observed.state=GeometryState::Available;observed.screen=clip;}
        // No fabricated screen rectangle for unavailable geometry. Its state
        // and exact local observation remain distinct from an empty hit area.
        return observed;
    }
    void FindViews(Ref& view,size_t depth,size_t& canvas,size_t& ux){
        Need(depth<MaxDepth&&++s.viewsRead<=MaxViews,ReadResult::Capacity);const auto at=view.Get().object;
        Need(visited.insert(at).second&&View(at),ReadResult::Structure);const auto type=VT(at);
        const auto& d=DocProf();
        if(type==d.CanvasViewVtable||type==d.CanvasOpenGLVtable){Need(canvas==SIZE_MAX,ReadResult::Ambiguous);canvas=Keep(std::move(view));return;}
        if(type==d.UXAdaptorVtable){Need(ux==SIZE_MAX,ReadResult::Ambiguous);ux=Keep(std::move(view));return;}
        Need(type!=d.WorkContainerVtable,ReadResult::Unsupported);
        Children(view,[&](Ref& child){FindViews(child,depth+1,canvas,ux);});
    }
    void BindModel(Document& doc,const Ref& view){
        const auto& d=DocProf();
        uintptr_t weakSlot=0;unsigned found=0;
        const auto vaultIndex=Properties(view,[&](uintptr_t node,uint32_t,uintptr_t holder){
            if(VT(holder)!=d.WeakCanvasHolderVtable)return;
            ++found;W<std::array<uint8_t,48>>(node);weakSlot=holder+8;
        });
        Need(found==1,ReadResult::Ambiguous);doc.weakCanvasSlot=weakSlot;
        auto canvas=Hold(s.held_[vaultIndex],weakSlot,true);Type(canvas.Get().object,d.CanvasVtable);
        doc.canvas=canvas.Get();Need(Same(W<Pair>(doc.canvas.object+0x50),doc.canvas),ReadResult::Structure);
        const auto canvasIndex=Keep(std::move(canvas));
        // PWElement's project backlink is weak (ctor/dtor adjust control+0x0c).
        // Lock the actual slot; a positive observed count is not ownership.
        auto project=Hold(s.held_[canvasIndex],doc.canvas.object+0x18,true);doc.project=project.Get();Type(doc.project.object,d.ProjectVtable);
        Need(Same(W<Pair>(doc.project.object+0xa0),doc.canvas),ReadResult::Structure);Keep(std::move(project));
        auto managerRef=Hold(s.held_[canvasIndex],doc.canvas.object+0x88);
        const auto manager=managerRef.Get().object;Type(manager,d.LayerManagerVtable);const auto managerIndex=Keep(std::move(managerRef));
        auto layer=Hold(s.held_[managerIndex],manager+8);doc.rootLayer=layer.Get();Type(doc.rootLayer.object,d.LayerVtable);Keep(std::move(layer));
        auto selected=Hold(s.held_[managerIndex],manager+0x18,false,true);doc.selectedLayer=selected.Get();
        if(selected){Type(doc.selectedLayer.object,d.LayerVtable);Keep(std::move(selected));}
    }
    void BindWindow(Document& doc,const Ref& adapter){
        const auto& d=DocProf();
        auto ux=Hold(adapter,adapter.Get().object+0x250);doc.uxRoot=ux.Get();Type(doc.uxRoot.object,d.UXRootVtable);
        const auto index=Keep(std::move(ux));const auto ids=W<std::array<uint32_t,2>>(doc.uxRoot.object+0x110);
        doc.instanceId=ids[0];doc.factoryId=ids[1];Need(ids[0]&&ids[1]&&ids[1]==R<uint32_t>(a.base+d.FactoryGlobal),ReadResult::Unsupported);
        const auto registry=W<uintptr_t>(a.base+d.InstanceGlobal),head=W<uintptr_t>(registry+8),count=W<uint64_t>(registry+0x10);
        Need(head&&count<=256,ReadResult::Capacity);auto node=W<uintptr_t>(head),previous=head;unsigned found=0;
        std::unordered_set<uintptr_t> seen;
        for(size_t n=0;n<count;++n){
            Need(node&&node!=head&&seen.insert(node).second,ReadResult::Structure);
            const auto link=W<std::array<uintptr_t,2>>(node);Need(link[1]==previous,ReadResult::Structure);
            const auto key=W<uint32_t>(node+0x10);
            if(key==ids[0]){
                ++found;W<uint32_t>(node+0x10);const auto callback=W<uintptr_t>(node+0x20);
                Need(R<uintptr_t>(callback)==a.base+d.RegistryCb0&&R<uintptr_t>(callback+8)==a.base+d.RegistryCb1,ReadResult::Unsupported);
                doc.hwnd=W<uintptr_t>(node+0x28);const auto wrapper=W<uintptr_t>(node+0x30);
                Need(W<uintptr_t>(node+0x38)==s.root.backend&&doc.hwnd,ReadResult::Structure);
                // The registry wrapper is borrowed only in this owner callback
                // without a pump or native getter. Holding UXRoot does not by
                // itself prevent explicit Stop from removing this wrapper.
                // Copy this actual slot now; recheck registry/ID before publish.
                auto surface=Hold(s.held_[index],wrapper);doc.surface=surface.Get();Type(doc.surface.object,d.SurfaceVtable);
                Need(W<uintptr_t>(doc.surface.object+8)==doc.hwnd,ReadResult::Structure);Keep(std::move(surface));doc.registryNode=node;
            }
            previous=node;node=link[0];
        }
        Need(node==head&&W<uintptr_t>(head+8)==previous&&found==1,ReadResult::Structure);
    }
    void Container(Ref& ref){
        const auto& d=DocProf();
        const auto container=ref.Get().object;const auto index=Keep(std::move(ref));
        const auto records=Vec(container+0x250,64,MaxDocs,DocumentListKind::Records);
        auto tabbar=Hold(s.held_[index],container+0x280);Type(tabbar.Get().object,d.WorkTabBarVtable);const auto bar=tabbar.Get().object;
        const auto barIndex=Keep(std::move(tabbar));const auto items=Vec(bar+0x278,16,MaxDocs,DocumentListKind::Tabs);
        Need((records.last-records.first)/64==(items.last-items.first)/16,ReadResult::Structure);
        std::unordered_map<uint32_t,size_t> tabKeys;
        for(auto pos=items.first;pos<items.last;pos+=16){auto item=Hold(s.held_[barIndex],pos);Type(item.Get().object,d.WorkTabVtable);
            const auto key=Key(item);Need(!tabKeys.count(key),ReadResult::Ambiguous);tabKeys.emplace(key,Keep(std::move(item)));}
        std::unordered_set<uint32_t> recordKeys;
        for(auto pos=records.first;pos<records.last;pos+=64){
            Need(s.documents.size()<MaxDocs,ReadResult::Capacity);const auto record=W<Record>(pos);
            const auto it=tabKeys.find(record.key);Need(it!=tabKeys.end()&&recordKeys.insert(record.key).second,ReadResult::Structure);
            Document doc{};doc.tabKey=record.key;doc.container=container;doc.tabbar=bar;doc.item=s.held_[it->second].Get();
            const auto tabGeometry=Geometry(s.held_[it->second]);
            doc.tabScreen=tabGeometry.screen;doc.tabLocal=tabGeometry.local;doc.tabGeometry=tabGeometry.state;
            auto close=Hold(s.held_[it->second],doc.item.object+0x240);Type(close.Get().object,d.CloseButtonVtable);
            Need(Same(W<Pair>(close.Get().object+0x28),doc.item),ReadResult::Structure);
            const auto closeGeometry=Geometry(close);doc.closeScreen=closeGeometry.screen;
            doc.closeLocal=closeGeometry.local;doc.closeGeometry=closeGeometry.state;Keep(std::move(close));
            doc.tabHitEligible=doc.tabGeometry==GeometryState::Available&&doc.closeGeometry==GeometryState::Available;
            auto work=Hold(s.held_[index],pos+8);Type(work.Get().object,d.ScrollViewVtable);
            Need(Same(W<Pair>(work.Get().object+0x28),s.held_[index].Get()),ReadResult::Structure);doc.workView=work.Get();
            const auto workIndex=Keep(std::move(work));size_t canvasIndex=SIZE_MAX,uxIndex=SIZE_MAX;
            Children(s.held_[workIndex],[&](Ref& child){FindViews(child,0,canvasIndex,uxIndex);});
            Need(canvasIndex!=SIZE_MAX&&uxIndex!=SIZE_MAX,ReadResult::Unsupported);
            doc.canvasView=s.held_[canvasIndex].Get();doc.uxAdaptor=s.held_[uxIndex].Get();
            BindModel(doc,s.held_[canvasIndex]);BindWindow(doc,s.held_[uxIndex]);s.documents.push_back(doc);
        }
    }
    void Walk(Ref& view,size_t depth){
        Need(depth<MaxDepth&&++s.viewsRead<=MaxViews,ReadResult::Capacity);
        const auto at=view.Get().object;Need(visited.insert(at).second&&View(at),ReadResult::Structure);
        if(VT(at)==DocProf().WorkContainerVtable){Container(view);return;}
        Children(view,[&](Ref& child){Walk(child,depth+1);});
    }
public:
    ReaderState(OwnerRefs& r,const ReaderAccess& access,Snapshot& snapshot,DocumentListObservations* observed=nullptr)
        :refs(r),a(access),s(snapshot),lists(observed){s.held_.reserve(MaxRefs);}
    void Metrics(const Snapshot& held,size_t index,ViewMetrics& out){
        // These are existing live Ref handles, not copied Pair values standing
        // in for ownership. No native copy/lock/release is added here.
        const auto heldPair=[&](Pair pair){
            Need(pair.object&&pair.control&&std::any_of(held.held_.begin(),held.held_.end(),
                [&](const Ref& ref){return Same(ref.Get(),pair);}),ReadResult::Ownership);
        };
        const auto& d=DocProf();
        const auto& doc=held.documents[index];heldPair(doc.canvasView);
        const auto type=VT(doc.canvasView.object);Need(type==d.CanvasViewVtable||type==d.CanvasOpenGLVtable,ReadResult::Type);
        const auto vault=W<Pair>(Add(doc.canvasView.object,0x1b0));heldPair(vault);
        Type(vault.object,d.VaultVtable);PropertyTable(doc.canvasView.object,vault.object);
        const auto wanted=W<uint32_t>(Add(a.base,d.ViewInfoKeyValue));out.detail=ReadResult::Ok;
        if(!wanted){out.issue=ViewMetricsIssue::KeyUninitialized;return;}
        unsigned found=0;std::array<double,2> values{};
        PropertyEntries(vault.object,[&](uintptr_t,uint32_t key,uintptr_t holder){
            if(key!=wanted)return;++found;Type(holder,d.ViewInfoHolderVtable);
            values=W<std::array<double,2>>(Add(holder,8));out.copiedQpc=MetricsClock();
        });
        if(!found){out.issue=ViewMetricsIssue::MissingKey;return;}
        Need(found==1,ReadResult::Ambiguous);
        if(!std::isfinite(values[0])||values[0]<=0||!std::isfinite(values[1])){
            out.issue=ViewMetricsIssue::InvalidValue;return;
        }
        if(!out.beganQpc||!out.copiedQpc){out.issue=ViewMetricsIssue::ClockUnavailable;return;}
        out.zoomPercent=values[0];out.rotationRaw=values[1];
        out.state=ViewMetricsState::Available;out.issue=ViewMetricsIssue::None;out.detail=ReadResult::Ok;
    }
    void Checks(bool checkRoot=true){
        for(const auto& ref:s.held_)Need(bool(ref),ReadResult::Ownership);
        for(const auto& w:s.watches_){std::array<uint8_t,64> now{};Read(w.address,now.data(),w.size);
            Need(std::memcmp(now.data(),w.bytes.data(),w.size)==0,ReadResult::Changed);}
        if(checkRoot){
            RootObservation now{};Need(a.observe&&a.observe(a.context,s.root.root,now)&&SameRoot(s.root,now),ReadResult::Changed);
            Need(now.owner==GetCurrentThreadId(),ReadResult::WrongOwner);
        }
        s.bytesRead=bytes;
    }
    void Capture(uintptr_t root){
        const auto& prof=BrushLabProfileV2::Active();
        const auto& d=prof.document;
        Need(a.base&&a.imageSize==prof.imageSize&&a.read&&a.observe,ReadResult::Root);
        Need(a.observe(a.context,root,s.root)&&s.root.root==root&&s.root.backend&&s.root.process&&s.root.creation,ReadResult::Root);
        Need(s.root.owner==GetCurrentThreadId(),ReadResult::WrongOwner);Need(s.root.canvases.size()<=MaxDocs,ReadResult::Capacity);
        std::unordered_set<uintptr_t> inventory;
        for(const auto& w:s.root.canvases)Need(w.hwnd&&inventory.insert(w.hwnd).second,ReadResult::Structure);
        const auto window=W<uintptr_t>(s.root.backend+0xc8);Type(window,prof.paint.WindowVtable);
        Need(W<uintptr_t>(window+0x20)==s.root.backend&&W<uintptr_t>(s.root.backend+0xd0)==root,ReadResult::Root);
        const auto anchor=refs.Anchor(window);const auto expected=W<Pair>(window+0x258);Ref sash;
        Need(refs.CopyRoot(anchor,reinterpret_cast<const Pair*>(window+0x258),sash)==Result::Ok&&Same(sash.Get(),expected),ReadResult::Ownership);
        Type(sash.Get().object,d.SashVtable);s.sash=sash.Get();
        auto win=Hold(sash,s.sash.object+0x240,true);s.window=win.Get();Need(s.window.object==window,ReadResult::Root);Keep(std::move(win));
        const auto sashIndex=Keep(std::move(sash));Children(s.held_[sashIndex],[&](Ref& child){Walk(child,0);});
        Need(s.documents.size()==inventory.size(),ReadResult::Unsupported);
        if(s.documents.empty()){s.active=SIZE_MAX;Checks();s.valid=true;return;}
        const auto keyboard=W<uintptr_t>(a.base+d.RootGlobal);Type(keyboard,d.KeyboardVtable);
        const auto model=W<uintptr_t>(keyboard+0x1d0);Type(model,d.ActiveModelVtable);
        const auto project=W<Pair>(model+0x100);Type(project.object,d.ProjectVtable);
        const auto canvas=W<Pair>(project.object+0xa0);Type(canvas.object,d.CanvasVtable);
        s.selectedCanvas=canvas.object;s.selectedProject=project.object;
        size_t active=SIZE_MAX;std::unordered_set<uintptr_t> usedWindows,usedCanvases;
        for(size_t n=0;n<s.documents.size();++n){const auto& doc=s.documents[n];
            Need(inventory.count(doc.hwnd)&&usedWindows.insert(doc.hwnd).second&&usedCanvases.insert(doc.canvas.object).second,ReadResult::Ambiguous);
            const auto w=std::find_if(s.root.canvases.begin(),s.root.canvases.end(),[&](const auto& v){return v.hwnd==doc.hwnd;});
            if(Same(doc.canvas,canvas)&&Same(doc.project,project)){Need(active==SIZE_MAX&&w->visible,ReadResult::Inactive);active=n;}
            else Need(!w->visible,ReadResult::Unsupported); // split simultaneous views need separate active policy
        }
        Need(active!=SIZE_MAX,ReadResult::Inactive);s.active=active;Checks();s.valid=true;
    }
};
ReadResult Reader::Capture(uintptr_t root,Snapshot& output,DocumentListObservations* lists) noexcept{
    if(lists)*lists={};
    if(output.valid||!output.held_.empty())return ReadResult::Busy;
    Snapshot candidate;
    try{ReaderState state(refs_,access_,candidate,lists);state.Capture(root);output=std::move(candidate);return ReadResult::Ok;}
    catch(ReadResult r){candidate.Clear();return r;}catch(...){candidate.Clear();return ReadResult::Capacity;}
}
ReadResult Reader::Validate(Snapshot& snapshot) noexcept{
    if(!snapshot.valid)return ReadResult::Inactive;
    if(snapshot.root.owner!=GetCurrentThreadId())return ReadResult::WrongOwner;
    try{ReaderState state(refs_,access_,snapshot);state.Checks();return ReadResult::Ok;}
    catch(ReadResult r){snapshot.valid=false;return r;}catch(...){snapshot.valid=false;return ReadResult::Capacity;}
}
void Reader::ReadViewMetrics(Snapshot& snapshot,ViewMetricsReport& out) noexcept {
    const DWORD error=GetLastError();out={};out.attempted=true;out.beganQpc=MetricsClock();
    LARGE_INTEGER frequency{};if(QueryPerformanceFrequency(&frequency)&&frequency.QuadPart>0)out.qpcFrequency=uint64_t(frequency.QuadPart);
    // Validate retains all existing identity/active/visibility requirements.
    out.mapping=Validate(snapshot);
    if(out.mapping==ReadResult::Ok&&snapshot.documents.size()<=out.documents.size()){
        out.count=snapshot.documents.size();
        std::array<Snapshot,32> diagnostics;
        for(size_t n=0;n<out.count;++n){const auto& doc=snapshot.documents[n];auto& value=out.documents[n];
            value.hwnd=doc.hwnd;value.tabKey=doc.tabKey;value.canvasView=doc.canvasView;
            value.canvas=doc.canvas;value.project=doc.project;value.beganQpc=MetricsClock();
            try{diagnostics[n].root=snapshot.root;ReaderState state(refs_,access_,diagnostics[n]);state.Metrics(snapshot,n,value);}
            catch(ReadResult r){value.detail=r;value.issue=ViewMetricsIssue::ReadFailure;
                value.state=r==ReadResult::Changed?ViewMetricsState::Changed:ViewMetricsState::Unavailable;}
            catch(...){value.detail=ReadResult::Capacity;value.issue=ViewMetricsIssue::ReadFailure;value.state=ViewMetricsState::Unavailable;}
        }
        out.mapping=Validate(snapshot);
        for(size_t n=0;n<out.count;++n){auto& value=out.documents[n];
            if(out.mapping!=ReadResult::Ok){value.state=ViewMetricsState::Changed;value.issue=ViewMetricsIssue::MappingChanged;value.detail=out.mapping;}
            else try{ReaderState state(refs_,access_,diagnostics[n]);state.Checks(false);value.verifiedQpc=MetricsClock();
                if(!value.verifiedQpc||value.verifiedQpc<value.copiedQpc||!out.qpcFrequency){
                    value.state=ViewMetricsState::Unavailable;value.issue=ViewMetricsIssue::ClockUnavailable;}
            }catch(ReadResult r){value.detail=r;value.issue=ViewMetricsIssue::ReadFailure;
                value.state=r==ReadResult::Changed?ViewMetricsState::Changed:ViewMetricsState::Unavailable;
            }catch(...){value.detail=ReadResult::Capacity;value.issue=ViewMetricsIssue::ReadFailure;value.state=ViewMetricsState::Unavailable;}
            // No stale/fallback number is published with an unavailable state.
            if(value.state!=ViewMetricsState::Available)value.zoomPercent=value.rotationRaw=0;
        }
    }
    out.endedQpc=MetricsClock();SetLastError(error);
}
bool Reader::Hit(const Snapshot& s,int32_t x,int32_t y,size_t& index) noexcept{
    if(!s.valid||s.root.owner!=GetCurrentThreadId())return false;size_t match=SIZE_MAX;
    const auto known=[](GeometryState state){return state==GeometryState::Available||state==GeometryState::Empty||state==GeometryState::Clipped;};
    for(const auto& d:s.documents)if(!known(d.tabGeometry)||!known(d.closeGeometry))return false;
    for(const auto& d:s.documents)if(d.closeGeometry==GeometryState::Available&&Has(d.closeScreen,x,y))return false;
    for(size_t n=0;n<s.documents.size();++n){const auto& d=s.documents[n];
        if(!d.tabHitEligible||d.tabGeometry!=GeometryState::Available||d.closeGeometry!=GeometryState::Available)continue;
        if(!Has(d.tabScreen,x,y))continue;
        if(match!=SIZE_MAX)return false;match=n;}
    if(match==SIZE_MAX)return false;index=match;return true;
}
}
