#pragma once
#include <cstddef>
template<class T,std::size_t N,class Matches,class Unused,class Age>
T* CacheSlot(T (&entries)[N],Matches matches,Unused unused,Age age){
    static_assert(N>0);
    for(auto& entry:entries)if(matches(entry))return &entry;
    for(auto& entry:entries)if(unused(entry))return &entry;
    T* oldest=&entries[0];
    for(auto& entry:entries)if(age(entry)<age(*oldest))oldest=&entry;
    return oldest;
}
