#include "platform/windows/dynamic_island/system_media_selection.h"
#include <cstdlib>
#include <iostream>
using namespace lume::platform::windows;
int main() {
    unsigned count=0; const auto check=[&](bool ok,const char* text){
        ++count;if(!ok){std::cerr<<text<<'\n';std::exit(1);}
    };
    const ExternalMediaTarget a{1,"track-a"}, b{2,"track-b"}, next{1,"track-next"};
    check(!SelectSystemMedia({}),"no available session");
    check(SelectSystemMedia({{a,false,false},{b,false,true}})==1,"current null: playing fallback");
    check(SelectSystemMedia({{{},true,false},{b,false,true}})==1,"invalid current skipped");
    check(SelectSystemMedia({{a,true,false},{b,false,true}})==0,"valid Windows current paused");
    check(SelectSystemMedia({{a,false,true},{b,false,true}},b)==1,"retain playing selection");
    check(SelectSystemMedia({{a,false,false},{b,false,true}},a)==1,"new playing outranks prior paused");
    check(SelectSystemMedia({{a,false,false}})==0,"paused metadata remains visible");
    check(!SystemMediaFresh(1,3002)&&SystemMediaFresh(1,3001)&&!SystemMediaFresh(0,1),"stale metadata removed");
    check(!UniqueSystemMediaTarget({{a,true,true},{a,false,true}},a),"identical app track ambiguous control");
    check(UniqueSystemMediaTarget({{a,true,true},{next,false,false}},next)==1,"same app different track uniquely targetable");
    check(!UniqueSystemMediaTarget({{next,true,true}},a),"track switch rejects queued old control");
    check(!UniqueSystemMediaTarget({{b,true,true}},a),"session switch rejects queued old control");
    std::cout<<"passed "<<count<<" pure session selection checks\n";
}
