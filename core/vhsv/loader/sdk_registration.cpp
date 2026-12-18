#include "loader/sdk_subset.h"
#include <cstring>
namespace vhsv::sdk {
namespace {
struct String {
    Strings* service;Object value{};
    String(Strings* s,const char* text):service(s){
        if(s->create_ascii(&value,text,static_cast<Int>(std::strlen(text)))!=success)value=nullptr;
    }
    ~String(){if(value)service->release(value);}
    String(const String&)=delete;
};
Strings* strings(Server& server){
    auto s=static_cast<Strings*>(server.services[0]);
    return s&&s->create_ascii&&s->release?s:nullptr;
}
}
bool register_module(Server& server){
    auto m=static_cast<ModuleInit*>(server.records[0]);auto s=strings(server);
    if(!m||!s||!server.host||!m->version||!m->id||!m->kind)return false;
    Int version=0;if(m->version(&version,server.host)!=success||version<1)return false;
    String id(s,module_id);
    return id.value&&m->id(server.host,id.value)==success&&m->kind(server.host,filter_kind)==success;
}
bool register_filter(Server& server){
    auto f=static_cast<FilterInit*>(server.records[5]);auto s=strings(server);
    if(!f||!s||!server.host||!f->category||!f->name||!f->preview||!f->blank||!f->targets)return false;
    String category(s,"CSP V-HSV"),name(s,"Native wheel + precision toggle [0.1.25]");
    const Int target=rgb_layer;
    return category.value&&name.value&&f->category(server.host,category.value,'v')==success
        &&f->name(server.host,name.value,'d')==success&&f->preview(server.host,0)==success
        &&f->blank(server.host,1)==success&&f->targets(server.host,&target,1)==success;
}
}
