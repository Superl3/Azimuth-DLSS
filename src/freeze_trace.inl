/* Optional bounded CPU boundary recorder, independent of text logging.
   File-backed shared memory lets a second process inspect a frozen game
   without waiting for any game lock or requiring an in-game flush.
   Never hold COM references, invoke GPU work, or block on a trace slot.
   The game and analyzer are separate processes; only published rows count. */
#include <stddef.h>
#include <stdlib.h>
#include "freeze_trace_api.h"
#define AZFT_ACTIVE_CAP 256u
#define AZFT_HISTORY_CAP 8192u
enum {AZFT_FREE=0,AZFT_WRITING=1,AZFT_PUBLISHED=2};
typedef struct {
    volatile LONG state;
    uint32_t kind,tid,hr;
    uint64_t id,begin,end,object,list,fence,value,recording,resolve,context;
} AzftEntry;
typedef struct {
    char magic[8];
    uint32_t version,entry_size,active_count,history_count,pid,reserved;
    uint64_t frequency;
    volatile LONG64 serial,history_serial,lost;
    AzftEntry active[AZFT_ACTIVE_CAP],history[AZFT_HISTORY_CAP];
} AzftMapping;
_Static_assert(sizeof(AzftEntry)==96,"freeze trace row layout");
_Static_assert(offsetof(AzftMapping,active)==64,"freeze trace header layout");
static AzftMapping *volatile azft_map;
static INIT_ONCE azft_once=INIT_ONCE_STATIC_INIT;
static int azft_enabled(void){return azft_map!=NULL;}
static uint64_t azft_qpc(void){
    LARGE_INTEGER q;
    return QueryPerformanceCounter(&q)?(uint64_t)q.QuadPart:0;
}
static BOOL CALLBACK azft_init_once(PINIT_ONCE once,PVOID parameter,PVOID *context){
    (void)once;(void)parameter;(void)context;
    wchar_t enabled[2],path[MAX_PATH];
    if(GetEnvironmentVariableW(L"FH2_FREEZE_TRACE",enabled,2)!=1||enabled[0]!=L'1')return TRUE;
    DWORD n=GetModuleFileNameW(NULL,path,ARRAYSIZE(path));
    if(!n||n>=ARRAYSIZE(path))goto failed;
    while(n&&path[n-1]!=L'\\')--n;
    if(!n||swprintf(path+n,ARRAYSIZE(path)-n,L"azimuth_freeze_%lu_%llu.bin",
        (unsigned long)GetCurrentProcessId(),(unsigned long long)GetTickCount64())<0)goto failed;
    LARGE_INTEGER freq;
    if(!QueryPerformanceFrequency(&freq)||freq.QuadPart<=0)goto failed;
    HANDLE file=CreateFileW(path,GENERIC_READ|GENERIC_WRITE,
        FILE_SHARE_READ|FILE_SHARE_WRITE|FILE_SHARE_DELETE,NULL,CREATE_NEW,FILE_ATTRIBUTE_NORMAL,NULL);
    if(file==INVALID_HANDLE_VALUE)goto failed;
    HANDLE mapping=CreateFileMappingW(file,NULL,PAGE_READWRITE,0,(DWORD)sizeof(AzftMapping),NULL);
    CloseHandle(file);
    if(!mapping)goto failed;
    AzftMapping *m=(AzftMapping *)MapViewOfFile(mapping,FILE_MAP_WRITE,0,0,sizeof(AzftMapping));
    CloseHandle(mapping);
    if(!m)goto failed;
    memset(m,0,sizeof(*m));
    m->version=1;m->entry_size=sizeof(AzftEntry);m->active_count=AZFT_ACTIVE_CAP;
    m->history_count=AZFT_HISTORY_CAP;m->pid=GetCurrentProcessId();m->frequency=(uint64_t)freq.QuadPart;
    memcpy(m->magic,"AZFREEZ1",8);
    InterlockedExchangePointer((PVOID volatile *)&azft_map,m);
    log_msg("FREEZE TRACE_ENABLED pid=%lu qpcFrequency=%llu bytes=%llu active=%u history=%u file=%ls",
        (unsigned long)m->pid,(unsigned long long)m->frequency,(unsigned long long)sizeof(*m),
        AZFT_ACTIVE_CAP,AZFT_HISTORY_CAP,path);
    return TRUE;
failed:
    log_msg("FREEZE TRACE_UNAVAILABLE error=%lu",(unsigned long)GetLastError());return TRUE;
}
static AzftEntry *azft_begin(unsigned kind,const void *object,const void *list,const void *fence,
                             uint64_t value,uint64_t recording,uint64_t resolve,uint64_t context){
    AzftMapping *m=azft_map;if(!m)return NULL;
    uint64_t id=(uint64_t)InterlockedIncrement64(&m->serial);
    for(unsigned k=0;k<AZFT_ACTIVE_CAP;++k){
        AzftEntry *e=&m->active[(id+k)%AZFT_ACTIVE_CAP];
        if(InterlockedCompareExchange(&e->state,AZFT_WRITING,AZFT_FREE)!=AZFT_FREE)continue;
        e->kind=kind;e->tid=GetCurrentThreadId();e->hr=(uint32_t)E_PENDING;
        e->id=id;e->begin=azft_qpc();e->end=0;
        e->object=(uintptr_t)object;e->list=(uintptr_t)list;e->fence=(uintptr_t)fence;
        e->value=value;e->recording=recording;e->resolve=resolve;e->context=context;
        InterlockedExchange(&e->state,AZFT_PUBLISHED);
        return e;
    }
    InterlockedIncrement64(&m->lost);return NULL;
}
static void azft_finish(AzftEntry *e,HRESULT hr,int replace_value,uint64_t value){
    if(!e)return;
    AzftMapping *m=azft_map;
    InterlockedExchange(&e->state,AZFT_WRITING);
    e->end=azft_qpc();e->hr=(uint32_t)hr;
    if(replace_value)e->value=value;
    uint64_t n=(uint64_t)InterlockedIncrement64(&m->history_serial);
    AzftEntry *h=&m->history[(n-1)%AZFT_HISTORY_CAP];
    LONG prior=InterlockedCompareExchange(&h->state,AZFT_WRITING,AZFT_FREE);
    if(prior==AZFT_PUBLISHED)prior=InterlockedCompareExchange(&h->state,AZFT_WRITING,AZFT_PUBLISHED);
    if(prior==AZFT_WRITING)InterlockedIncrement64(&m->lost);
    else{
        /* Slot state is already WRITING; publish only after the entire row. */
        memcpy((char *)h+sizeof(h->state),(const char *)e+sizeof(e->state),sizeof(*h)-sizeof(h->state));
        InterlockedExchange(&h->state,AZFT_PUBLISHED);
    }
    InterlockedExchange(&e->state,AZFT_FREE);
}

static void azft_end(AzftEntry *e,HRESULT hr){azft_finish(e,hr,0,0);}
static void azft_end_value(AzftEntry *e,HRESULT hr,uint64_t value){azft_finish(e,hr,1,value);}

static void *__cdecl azft_bridge_begin(unsigned kind,const void *object,const void *list,const void *fence,
    uint64_t value,uint64_t recording,uint64_t resolve,uint64_t context){
    return azft_begin(kind,object,list,fence,value,recording,resolve,context);
}
static void __cdecl azft_bridge_end(void *entry,int32_t hr){azft_end((AzftEntry *)entry,(HRESULT)hr);}
