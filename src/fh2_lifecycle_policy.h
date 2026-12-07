#ifndef FH2_LIFECYCLE_POLICY_H
#define FH2_LIFECYCLE_POLICY_H

#include <stddef.h>
#include <stdint.h>
#include <string.h>

/* The Extra Options log is a startup hint, never a per-frame FG permit.
   Only complete, bounded lines in the observed current-process tail count. */
#define AZFH2_LIFECYCLE_LINE_CAP 1024u
typedef enum Azfh2LifecycleEvent {
    AZFH2_LIFE_NONE,
    AZFH2_LIFE_FREE_ROAM_ENTER,
    AZFH2_LIFE_RACE_ENTER,
    AZFH2_LIFE_FREE_ROAM_COMPLETE,
    AZFH2_LIFE_RACE_COMPLETE,
    AZFH2_LIFE_UNPAIRED_COMPLETE,
    AZFH2_LIFE_GARAGE_REQUEST,
    AZFH2_LIFE_GARAGE_ACCEPTED,
    AZFH2_LIFE_DROPPED_LINE
} Azfh2LifecycleEvent;
typedef struct Azfh2Lifecycle {
    char line[AZFH2_LIFECYCLE_LINE_CAP];
    size_t length;
    uint64_t offset;
    unsigned dropping, loading, ready;
} Azfh2Lifecycle;
typedef void (*Azfh2LifecycleCallback)(void *,Azfh2LifecycleEvent,const char *,uint64_t);

static inline void azfh2_lifecycle_reset(Azfh2Lifecycle *s,uint64_t offset,
                                        unsigned keep_ready,unsigned skip_partial){
    unsigned ready=keep_ready?s->ready:0;
    memset(s,0,sizeof(*s));s->offset=offset;s->ready=ready;s->dropping=skip_partial!=0;
}
static inline int azfh2_complete_line(const char *line){
    static const char prefix[]="LOCAL DESIGNS: loading complete; ready designs=";
    if(strncmp(line,prefix,sizeof(prefix)-1))return 0;
    const char *p=line+sizeof(prefix)-1;
    if(*p<'0'||*p>'9')return 0;
    do{++p;}while(*p>='0'&&*p<='9');
    return *p==0;
}
static inline Azfh2LifecycleEvent azfh2_lifecycle_line(Azfh2Lifecycle *s){
    if(!strcmp(s->line,"LOCAL DESIGNS: final free-roam loading gate entered.")){
        s->loading=1;return AZFH2_LIFE_FREE_ROAM_ENTER;
    }
    if(!strcmp(s->line,"LOCAL DESIGNS: native race loading gate entered.")){
        s->loading=2;return AZFH2_LIFE_RACE_ENTER;
    }
    if(azfh2_complete_line(s->line)){
        unsigned loading=s->loading;s->loading=0;
        if(loading==1){s->ready=1;return AZFH2_LIFE_FREE_ROAM_COMPLETE;}
        return loading==2?AZFH2_LIFE_RACE_COMPLETE:AZFH2_LIFE_UNPAIRED_COMPLETE;
    }
    if(!strcmp(s->line,"GARAGE: normal pause-menu exit requested; waiting for native location activation."))
        return AZFH2_LIFE_GARAGE_REQUEST;
    if(!strcmp(s->line,"GARAGE: native location activation accepted."))
        return AZFH2_LIFE_GARAGE_ACCEPTED;
    return AZFH2_LIFE_NONE;
}
static inline void azfh2_lifecycle_feed(Azfh2Lifecycle *s,const char *bytes,size_t size,
                                       Azfh2LifecycleCallback callback,void *context){
    for(size_t i=0;i<size;++i){
        unsigned char ch=(unsigned char)bytes[i];
        ++s->offset;
        if(ch=='\n'){
            Azfh2LifecycleEvent event=AZFH2_LIFE_DROPPED_LINE;
            if(!s->dropping){
                if(s->length&&s->line[s->length-1]=='\r')--s->length;
                s->line[s->length]=0;event=azfh2_lifecycle_line(s);
            }else{s->line[0]=0;s->loading=0;}
            if(event!=AZFH2_LIFE_NONE&&callback)callback(context,event,s->line,s->offset);
            s->length=0;s->dropping=0;
        }else if(!s->dropping){
            if(!ch||s->length+1>=sizeof(s->line)){
                /* An unobserved line might have changed the load kind. */
                s->dropping=1;s->length=0;s->loading=0;
            }else{s->line[s->length++]=(char)ch;}
        }
    }
}

/* Cursor changes are separate from parser state so rotation/truncation
   cannot pair an old free-roam enter with a new file's completion. */
typedef struct Azfh2LogCursor {
    uint64_t file_id,size,offset;
    uint32_t volume;
    unsigned known;
} Azfh2LogCursor;
typedef enum Azfh2LogChange {
    AZFH2_LOG_SAME,AZFH2_LOG_FIRST,AZFH2_LOG_REPLACED,AZFH2_LOG_TRUNCATED
} Azfh2LogChange;
static inline void azfh2_log_baseline(Azfh2LogCursor *c,uint32_t volume,uint64_t file_id,uint64_t size){
    c->volume=volume;c->file_id=file_id;c->size=size;c->offset=size;c->known=1;
}
static inline Azfh2LogChange azfh2_log_refresh(Azfh2LogCursor *c,uint32_t volume,
                                             uint64_t file_id,uint64_t size){
    Azfh2LogChange change=AZFH2_LOG_SAME;
    if(!c->known)change=AZFH2_LOG_FIRST;
    else if(c->volume!=volume||c->file_id!=file_id)change=AZFH2_LOG_REPLACED;
    else if(size<c->size||size<c->offset)change=AZFH2_LOG_TRUNCATED;
    if(change!=AZFH2_LOG_SAME)c->offset=0;
    c->known=1;c->volume=volume;c->file_id=file_id;c->size=size;
    return change;
}
static inline size_t azfh2_log_read_size(const Azfh2LogCursor *c,size_t cap){
    uint64_t remaining=c->size>c->offset?c->size-c->offset:0;
    return remaining>(uint64_t)cap?cap:(size_t)remaining;
}
#endif
