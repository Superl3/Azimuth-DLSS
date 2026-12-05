#include "streamline_frame_contract.h"
#include <cstdio>
#include <memory>
using namespace azfg;
static Version v(Id packet=7,Id sub=1){Version x{};x.packet=packet;x.resolve=10;x.record=12;x.game_record=13;x.queue=2;x.submit=sub;x.execute=sub;return x;}
static Transfer c(Id dst=1){Transfer x{};x.src=4;x.dst=dst;x.queue=1;x.record=20;x.lifetime=21;x.submit=2;x.execute=2;return x;}
static void copy_first(FrameContract &m){m.generation(3);m.wait({1,8,9,10,11});m.copy(c(),12);m.finish(2,13,true);}
static void producer(FrameContract &m){m.write(4,v());m.finish(1,15,true);m.signal({2,8,9,16,17});}
// Keep checks active with NDEBUG and produce a useful CI failure message.
#define CHECK(expr) do { if(!(expr)){std::fprintf(stderr,"FAIL line %d: %s\n",__LINE__,#expr);return 1;} } while(false)
int main(){
    auto storage=std::make_unique<FrameContract>();
    auto &m=*storage;
    std::printf("FrameContract bytes=%zu\n",sizeof(FrameContract));std::fflush(stdout);
    {m.reset();copy_first(m);producer(m);auto d=m.take(1,1,18);CHECK(d.candidate&&d.source.packet==7&&d.copy.lifetime==21);CHECK(!m.take(1,1,19).candidate);}
    {m.reset();copy_first(m);CHECK(!m.take(1,1,14).candidate);producer(m);CHECK(!m.take(1,1,18).candidate);}
    {m.reset();copy_first(m);producer(m);CHECK(!m.take(1,1,16).candidate);}
    {m.reset();copy_first(m);producer(m);m.write(4,v(0,3));m.finish(3,18,true);CHECK(!m.take(1,1,19).candidate);}
    {m.reset();copy_first(m);producer(m);m.write(4,v(8,3));m.finish(3,18,true);CHECK(!m.take(1,1,19).candidate);}
    {m.reset();copy_first(m);producer(m);m.invalidate_destination(1);CHECK(!m.take(1,1,18).candidate);}
    {m.reset();copy_first(m);producer(m);m.generation(4);CHECK(!m.take(1,1,18).candidate);}
    {m.reset();copy_first(m);producer(m);m.signal({3,8,10,18,19});CHECK(!m.take(1,1,20).candidate);}
    {m.reset();copy_first(m);producer(m);m.signal({2,8,9,18,19});CHECK(!m.take(1,1,20).candidate);}
    {m.reset();m.generation(3);m.wait({1,8,8,10,11});producer(m);m.wait({1,8,9,18,19});m.copy(c(),20);m.finish(2,21,true);CHECK(m.take(1,1,22).candidate);}
    {m.reset();m.generation(3);m.wait({1,8,9,10,11});m.copy(c(),12);m.finish(2,13,false);producer(m);CHECK(!m.take(1,1,18).candidate);}
    {m.reset();copy_first(m);m.write(4,v());m.finish(1,15,false);m.signal({2,8,9,16,17});CHECK(!m.take(1,1,18).candidate);}
    {m.reset();copy_first(m);producer(m);m.gap();CHECK(!m.take(1,1,18).candidate);}
    {m.reset();copy_first(m);producer(m);CHECK(!m.take(1,3,18).candidate);}
    {m.reset();m.generation(3);for(Id k=1;k<=33;k++){m.wait({1,k,1,8,9});m.signal({2,k,1,10,11});}CHECK(m.capped());CHECK(!m.take(1,1,18).candidate);}
    {m.reset();copy_first(m);for(Id k=20;k<2000;k++)m.signal({2,k,1,10,11});producer(m);CHECK(!m.capped()&&m.take(1,1,18).candidate);}
    {m.reset();copy_first(m);producer(m);CHECK(m.take(1,1,18).candidate);auto next=c(2);next.submit=3;next.execute=3;m.copy(next,19);m.finish(3,20,true);CHECK(!m.take(2,1,21).candidate);}
    // Reuse the same object after a coverage failure and after a consumed packet.
    {m.reset();copy_first(m);producer(m);m.gap();CHECK(m.capped());m.reset();CHECK(!m.capped());CHECK(!m.take(1,1,18).candidate);copy_first(m);producer(m);CHECK(m.take(1,1,18).candidate);m.reset();copy_first(m);producer(m);CHECK(m.take(1,1,18).candidate);}
    puts("PASS 18 observed-frame-contract scenarios (no strict eligibility)");
    {m.reset();copy_first(m);producer(m);CHECK(!m.read_to_render_target(1,2,3));
     CHECK(m.read_to_render_target(1,1,3));m.finish(3,18,true);
     auto d=m.take(1,1,19);CHECK(d.candidate&&d.copy.read_end==18&&d.copy.execute==2);}
    {m.reset();copy_first(m);producer(m);CHECK(m.read_to_render_target(1,1,3));
     CHECK(!m.take(1,1,18).candidate);m.finish(3,19,true);CHECK(!m.take(1,1,20).candidate);}
    {m.reset();copy_first(m);producer(m);CHECK(m.read_to_render_target(1,1,3));
     m.finish(3,18,false);CHECK(!m.take(1,1,19).candidate);}
    {m.reset();copy_first(m);producer(m);CHECK(m.read_to_render_target(1,1,3));
     m.finish(3,18,true);m.invalidate_destination(1);CHECK(!m.take(1,1,19).candidate);}
    puts("PASS 4 post-copy read scenarios (queue, publication, failure, overwrite)");
}
