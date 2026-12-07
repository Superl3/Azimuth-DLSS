#include "streamline_chain_policy.h"
#include <cstdio>
#include <mutex>
#include <thread>
#include <atomic>
using namespace azchain;
#define CHECK(x) do{if(!(x)){std::fprintf(stderr,"FAIL chain policy line %d\n",__LINE__);return 1;}}while(0)
int main(){
    Stamp a{123,3,9};
    CHECK(publishable(a,a,false));
    CHECK(!publishable(a,{124,3,9},false));
    CHECK(!publishable(a,{123,4,9},false));
    CHECK(!publishable(a,{123,3,10},false));
    CHECK(!publishable(a,a,true));
    CHECK(!publishable({0,3,9},{0,3,9},false));
    CHECK(current_buffer(1,1,3,100,100,42,42));
    CHECK(!current_buffer(1,2,3,100,100,42,42));
    CHECK(!current_buffer(3,3,3,100,100,42,42));
    CHECK(!current_buffer(1,1,3,101,100,42,42));
    CHECK(!current_buffer(1,1,3,100,100,43,42));
    CHECK(!current_buffer(1,1,3,0,0,42,42));
    CHECK(!current_buffer(1,1,3,100,100,0,0));
    struct Guard {
        std::unique_lock<std::mutex> g;
        explicit Guard(std::mutex &m):g(m){}
        void release(){g.unlock();}
        void acquire(){g.lock();}
    };
    std::mutex metadata;
    Guard g(metadata);
    Stamp live=a;
    std::atomic<bool> worker_acquired{false};
    bool nested_called=false;
    CHECK(!observe_unlocked(g,2,[&]{nested_called=true;}));
    CHECK(!nested_called&&g.g.owns_lock());
    // The external observation synchronously needs a different thread to
    // enter metadata. It must be able to do so before the query returns.
    // try_lock means a broken implementation fails rather than hanging CI.
    CHECK(observe_unlocked(g,1,[&]{
        std::thread worker([&]{
            std::unique_lock<std::mutex> lock(metadata,std::try_to_lock);
            if(lock){worker_acquired=true;++live.revision;}
        });
        worker.join();
    }));
    CHECK(worker_acquired&&g.g.owns_lock());
    CHECK(!publishable(a,live,false));
    std::puts("PASS FH2 chain observation: reentrant worker, nested refusal, generation/revision/identity and current buffer checks");
    return 0;
}
