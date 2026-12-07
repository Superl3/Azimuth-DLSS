#pragma once
#include <array>
#include <cstdint>

// Observed-only FH2 frame contract. No GPU calls, waits, SDK tags, or strict
// provenance. All entry points are serialized by the caller's metadata lock.
namespace azfg {
using Id=std::uint64_t;
struct Version {
    Id cookie=0,version=0,packet=0,resolve=0,record=0,game_record=0;
    Id queue=0,submit=0,execute=0,end=0;
};
struct Edge { Id queue=0,fence=0,value=0,begin=0,end=0; };
struct Signal { Edge edge; std::array<Version,8> sources{}; };
struct Owner { Id fence=0,queue=0,value=0,end=0; bool ambiguous=false; };
struct Transfer {
    Id src=0,dst=0,queue=0,record=0,lifetime=0,submit=0,execute=0,end=0;
    Id read_submit=0,read_end=0;
    std::array<Edge,16> waits{};
};
struct Decision {
    const char *reason="no_copy";
    Transfer copy{}; Version source{}; Edge wait{},signal{};
    bool candidate=false;
};
class FrameContract {
    Id generation_=0,serial_=0,last_copy_cut_=0,last_packet_=0;
    bool capped_=false;
    std::array<Version,8> sources_{};
    std::array<Transfer,4> copies_{};
    std::array<Edge,64> waits_{};
    std::array<Owner,32> owners_{};
    std::array<Signal,256> signals_{};
    unsigned next_signal_=0;
    template<class T, class Key> static typename T::value_type *slot(T &a,Id id,Key key){
        for(auto &x:a)if(key(x)==id)return &x;
        for(auto &x:a)if(!key(x))return &x;
        return nullptr;
    }
    Version *source(Id cookie){for(auto &x:sources_)if(x.cookie==cookie)return &x;return nullptr;}
public:
    void reset(){
        // Do not materialize a second large FrameContract on a render thread's stack.
        generation_=serial_=last_copy_cut_=last_packet_=0;
        capped_=false;next_signal_=0;
        sources_.fill(Version{});copies_.fill(Transfer{});waits_.fill(Edge{});
        owners_.fill(Owner{});signals_.fill(Signal{});
    }
    void generation(Id g){if(generation_!=g){reset();generation_=g;}}
    void gap(){capped_=true;copies_={};}
    bool capped()const{return capped_;}
    bool has_copy(Id dst)const{for(const auto &c:copies_)if(dst&&c.dst==dst)return true;return false;}
    // Called BEFORE native Execute: old contents are invalidated immediately.
    void write(Id cookie,Version v){
        if(!cookie||capped_)return;
        auto *s=slot(sources_,cookie,[](const Version &x){return x.cookie;});
        if(!s){capped_=true;return;}
        v.cookie=cookie;v.version=++serial_;v.end=0;*s=v;
    }
    void invalidate_destination(Id dst){for(auto &c:copies_)if(c.dst==dst)c={};}
    // The caller proved a read-only use returning this destination to RTV
    // state on the same queue. Do not expose it until Execute has forwarded.
    bool read_to_render_target(Id dst,Id queue,Id submit){
        if(capped_||!dst||!queue||!submit)return false;
        for(auto &c:copies_)if(c.dst==dst&&c.queue==queue&&c.end&&c.submit<submit&&!c.read_submit){
            c.read_submit=submit;return true;
        }
        return false;
    }
    void wait(Edge e){
        if(capped_||!e.queue||!e.fence||!e.value||!e.begin||e.end<e.begin)return;
        Edge *empty=nullptr;
        for(auto &w:waits_){
            if(w.queue==e.queue&&w.fence==e.fence){
                if(w.end>e.begin){capped_=true;return;}
                w=e;return;
            }
            if(!w.fence&&!empty)empty=&w;
        }
        if(empty)*empty=e;else capped_=true;
    }
    void signal(Edge e){
        if(capped_||!e.queue||!e.fence||!e.value||!e.begin||e.end<e.begin)return;
        bool watched=false;for(auto &w:waits_)if(w.fence==e.fence)watched=true;
        if(!watched)return;
        auto *o=slot(owners_,e.fence,[](const Owner &x){return x.fence;});
        if(!o){capped_=true;return;}
        if(!o->fence)*o={e.fence,e.queue,e.value,e.end,false};
        else {
            if(o->queue!=e.queue||e.value<=o->value||o->end>e.begin)o->ambiguous=true;
            o->value=e.value;o->end=e.end;
        }
        Signal s{};s.edge=e;
        unsigned i=0;
        for(auto &v:sources_)if(v.packet&&v.queue==e.queue&&v.end&&v.end<=e.begin)s.sources[i++]=v;
        signals_[next_signal_++%signals_.size()]=s;
    }
    // Only the existing waits returned before this copy's pre-forward snapshot
    // are captured. A signal may arrive later, but never after Present's cut.
    void copy(Transfer c,Id now){
        invalidate_destination(c.dst);
        auto previous=last_copy_cut_;last_copy_cut_=now;
        if(capped_||!c.src||!c.dst||c.src==c.dst||!c.queue||!c.record||!c.lifetime||!c.submit||!c.execute)return;
        unsigned i=0;for(auto &w:waits_)if(w.queue==c.queue&&w.end>previous&&w.end<=now){
            if(i==c.waits.size()){capped_=true;return;}c.waits[i++]=w;
        }
        auto *s=slot(copies_,c.dst,[](const Transfer &x){return x.dst;});
        if(!s){capped_=true;return;}c.end=0;*s=c;
    }
    // Called only after actual Execute and successful private fence Signal.
    void finish(Id submit,Id end,bool ok){
        for(auto &v:sources_)if(v.submit==submit){if(ok)v.end=end;else v.packet=0;}
        for(auto &c:copies_)if(c.submit==submit){if(ok)c.end=end;else c={};}
        for(auto &c:copies_)if(c.read_submit==submit){if(ok)c.read_end=end;else c={};}
    }
    // Once per destination Present, even on failure. Never revisit this call.
    Decision take(Id dst,Id queue,Id now){
        Decision d;
        for(auto &c:copies_)if(c.dst==dst){d.copy=c;c={};break;}
        if(capped_){d.reason="coverage_limit";return d;}
        if(!d.copy.dst)return d;
        if(d.copy.queue!=queue||!d.copy.end||d.copy.end>now){d.reason="copy_not_published";return d;}
        if(d.copy.read_submit&&(!d.copy.read_end||d.copy.read_end>now)){d.reason="read_not_published";return d;}
        auto *current=source(d.copy.src);
        if(!current||!current->packet||!current->end||current->end>now){d.reason="source_not_published";return d;}
        unsigned matches=0;
        for(auto &w:d.copy.waits)if(w.fence){
            const Owner *o=nullptr;for(auto &x:owners_)if(x.fence==w.fence)o=&x;
            if(!o||o->ambiguous||o->queue==queue)continue;
            for(auto &s:signals_)if(s.edge.fence==w.fence&&s.edge.value==w.value&&s.edge.queue==o->queue&&s.edge.end<=now){
                for(auto &v:s.sources)if(v.cookie==current->cookie&&v.version==current->version&&v.packet==current->packet&&v.end&&v.end<=s.edge.begin){
                    d.source=v;d.wait=w;d.signal=s.edge;++matches;
                }
            }
        }
        if(matches!=1){d.reason=matches?"ambiguous_edge":"no_current_exact_edge";return d;}
        if(d.source.packet<=last_packet_){d.reason="packet_already_used";return d;}
        last_packet_=d.source.packet;d.candidate=true;d.reason="observed_edge";return d;
    }
};
}
