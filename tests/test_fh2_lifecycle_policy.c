#include <assert.h>
#include <stdio.h>
#include <string.h>
#include "../src/fh2_lifecycle_policy.h"

static const char enter[]="LOCAL DESIGNS: final free-roam loading gate entered.\r\n";
static const char race[]="LOCAL DESIGNS: native race loading gate entered.\r\n";
static const char done[]="LOCAL DESIGNS: loading complete; ready designs=0\r\n";
typedef struct Observed {unsigned counts[AZFH2_LIFE_DROPPED_LINE+1];uint64_t offset;} Observed;
static void observe(void *ctx,Azfh2LifecycleEvent event,const char *line,uint64_t offset){
    Observed *o=(Observed *)ctx;assert(event>AZFH2_LIFE_NONE&&event<=AZFH2_LIFE_DROPPED_LINE);
    if(event!=AZFH2_LIFE_DROPPED_LINE)assert(line[0]);
    ++o->counts[event];assert(offset>o->offset);o->offset=offset;
}
static void feed(Azfh2Lifecycle *s,const char *line,Observed *o){
    azfh2_lifecycle_feed(s,line,strlen(line),o?observe:NULL,o);
}
int main(void){
    /* Completion without enter, or an unterminated line, cannot authorize. */
    Azfh2Lifecycle s={0};Observed o={0};
    feed(&s,done,&o);assert(!s.ready&&o.counts[AZFH2_LIFE_UNPAIRED_COMPLETE]==1);
    feed(&s,enter,&o);assert(!s.ready);
    azfh2_lifecycle_feed(&s,done,sizeof(done)-2,observe,&o);assert(!s.ready);
    feed(&s,"\n",&o);assert(s.ready&&o.counts[AZFH2_LIFE_FREE_ROAM_COMPLETE]==1);

    /* Every possible split, including CR/LF, preserves ordered parsing. */
    char pair[sizeof(enter)+sizeof(done)];snprintf(pair,sizeof(pair),"%s%s",enter,done);
    for(size_t split=0;split<=strlen(pair);++split){
        Azfh2Lifecycle part={0};Observed events={0};
        azfh2_lifecycle_feed(&part,pair,split,observe,&events);
        azfh2_lifecycle_feed(&part,pair+split,strlen(pair)-split,observe,&events);
        assert(part.ready&&events.counts[AZFH2_LIFE_FREE_ROAM_ENTER]==1&&
               events.counts[AZFH2_LIFE_FREE_ROAM_COMPLETE]==1);
    }

    /* Startup latch stays open through later observed race/loading cycles;
       this reader is not a runtime FG override or cutscene classifier. */
    feed(&s,race,&o);feed(&s,done,&o);assert(s.ready&&o.counts[AZFH2_LIFE_RACE_COMPLETE]==1);
    feed(&s,enter,&o);feed(&s,done,&o);assert(s.ready&&o.counts[AZFH2_LIFE_FREE_ROAM_COMPLETE]==2);
    Azfh2Lifecycle first_race={0};feed(&first_race,enter,NULL);feed(&first_race,race,NULL);
    feed(&first_race,done,NULL);assert(!first_race.ready);

    /* The stale baseline is never parsed, including a partial old line. */
    Azfh2LogCursor cursor={0};azfh2_log_baseline(&cursor,1,100,4000);
    assert(cursor.offset==4000&&azfh2_log_read_size(&cursor,8192)==0);
    Azfh2Lifecycle tail={0};azfh2_lifecycle_reset(&tail,cursor.offset,0,1);
    feed(&tail,pair,NULL);assert(!tail.ready); /* first enter is discarded */
    feed(&tail,pair,NULL);assert(tail.ready);

    /* Multiple bounded reads progress through a backlog larger than 8 KiB. */
    char backlog[24000];size_t used=0;
    while(used<20000){memcpy(backlog+used,"ordinary log line\n",18);used+=18;}
    memcpy(backlog+used,pair,strlen(pair));used+=strlen(pair);
    Azfh2Lifecycle large={0};Azfh2LogCursor big={0};
    assert(azfh2_log_refresh(&big,1,200,used)==AZFH2_LOG_FIRST);
    unsigned reads=0;
    while(big.offset<big.size){size_t n=azfh2_log_read_size(&big,8192);assert(n&&n<=8192);
        azfh2_lifecycle_feed(&large,backlog+big.offset,n,NULL,NULL);big.offset+=n;++reads;}
    assert(reads==3&&large.ready&&large.offset==used);

    /* Rotation and truncation erase unpaired enter/partial state. */
    Azfh2Lifecycle rotated={0};feed(&rotated,enter,NULL);
    assert(azfh2_log_refresh(&big,1,201,100)==AZFH2_LOG_REPLACED&&big.offset==0);
    azfh2_lifecycle_reset(&rotated,0,1,0);feed(&rotated,done,NULL);assert(!rotated.ready);
    feed(&rotated,enter,NULL);big.offset=80;
    assert(azfh2_log_refresh(&big,1,201,50)==AZFH2_LOG_TRUNCATED&&big.offset==0);
    azfh2_lifecycle_reset(&rotated,0,1,0);feed(&rotated,done,NULL);assert(!rotated.ready);
    feed(&rotated,pair,NULL);assert(rotated.ready);
    azfh2_lifecycle_reset(&rotated,0,1,0);assert(rotated.ready); /* one-time latch */
    assert(azfh2_log_refresh(&big,2,201,50)==AZFH2_LOG_REPLACED);

    /* Lost/oversized/binary lines cannot bridge a startup authorization. */
    Azfh2Lifecycle bad={0};feed(&bad,enter,NULL);
    char oversized[AZFH2_LIFECYCLE_LINE_CAP+10];memset(oversized,'x',sizeof(oversized));
    azfh2_lifecycle_feed(&bad,oversized,sizeof(oversized),NULL,NULL);feed(&bad,"\n",NULL);
    feed(&bad,done,NULL);assert(!bad.ready);feed(&bad,pair,NULL);assert(bad.ready);
    azfh2_lifecycle_reset(&bad,0,0,0);feed(&bad,enter,NULL);
    const char binary[]={'x',0,'y','\n'};azfh2_lifecycle_feed(&bad,binary,sizeof(binary),NULL,NULL);
    feed(&bad,done,NULL);assert(!bad.ready);
    feed(&bad,enter,NULL);feed(&bad,"LOCAL DESIGNS: loading complete; ready designs=oops\n",NULL);
    assert(!bad.ready);feed(&bad,done,NULL);assert(bad.ready);
    puts("PASS FH2 lifecycle: partial lines, bounded backlog, stale baseline, rotation/truncation and one-time startup latch");
    return 0;
}
