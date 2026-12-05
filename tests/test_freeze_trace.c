/* Exercise the actual mapped writer under real Windows threads. */
#include <windows.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <assert.h>
static void log_msg(const char *fmt,...){(void)fmt;}
#include "../src/freeze_trace.inl"
static DWORD WINAPI flood(LPVOID arg){
    uintptr_t thread=(uintptr_t)arg;
    for(unsigned i=0;i<25000;++i){
        void *e=azft_bridge_begin(AZFT_EXECUTE,(void *)thread,NULL,NULL,i,0,0,0);
        azft_bridge_end(e,S_OK);
    }
    return 0;
}
int main(void){
    assert(!azft_enabled());
    assert(!azft_begin(AZFT_EXECUTE,NULL,NULL,NULL,0,0,0,0));
    assert(SetEnvironmentVariableW(L"FH2_FREEZE_TRACE",L"1"));
    assert(InitOnceExecuteOnce(&azft_once,azft_init_once,NULL,NULL));
    assert(azft_enabled());
    AzftMapping *m=azft_map;
    assert(!memcmp(m->magic,"AZFREEZ1",8)&&m->entry_size==96&&m->frequency);
    AzftEntry *stuck=azft_begin(AZFT_PRESENT,(void *)1,NULL,NULL,2,3,4,5);
    assert(stuck&&stuck->state==AZFT_PUBLISHED);
    uint64_t id=stuck->id,begin=stuck->begin;
    HANDLE workers[4];
    for(uintptr_t i=0;i<4;++i){workers[i]=CreateThread(NULL,0,flood,(void *)(i+1),0,NULL);assert(workers[i]);}
    assert(WaitForMultipleObjects(4,workers,TRUE,60000)==WAIT_OBJECT_0);
    for(unsigned i=0;i<4;++i)CloseHandle(workers[i]);
    assert(stuck->state==AZFT_PUBLISHED&&stuck->id==id&&stuck->begin==begin&&!stuck->end);
    assert(m->history_serial>=100000-m->lost);
    for(unsigned i=0;i<AZFT_HISTORY_CAP;++i)assert(m->history[i].state!=AZFT_WRITING);
    AzftEntry *held[AZFT_ACTIVE_CAP-1];
    for(unsigned i=0;i<AZFT_ACTIVE_CAP-1;++i){held[i]=azft_begin(AZFT_QUEUE_WAIT,NULL,NULL,NULL,0,0,0,0);assert(held[i]);}
    LONG64 before=m->lost;
    assert(!azft_begin(AZFT_QUEUE_WAIT,NULL,NULL,NULL,0,0,0,0)&&m->lost==before+1);
    assert(stuck->state==AZFT_PUBLISHED&&stuck->id==id);
    for(unsigned i=0;i<AZFT_ACTIVE_CAP-1;++i)azft_end(held[i],S_OK);
    azft_end(stuck,E_FAIL);
    assert(stuck->state==AZFT_FREE);
    int found=0;
    for(unsigned i=0;i<AZFT_HISTORY_CAP;++i){
        AzftEntry *e=&m->history[i];
        if(e->state==AZFT_PUBLISHED&&e->id==id){assert(e->hr==(uint32_t)E_FAIL&&e->end>=e->begin);found=1;}
    }
    assert(found);
    AzftEntry *latency=azft_begin(AZFT_DXGI_GET_WAITABLE,(void *)8,NULL,NULL,0,9,1,0);
    assert(latency&&latency->value==0);
    id=latency->id;azft_end_value(latency,S_OK,UINT64_C(0x123456789));
    found=0;
    for(unsigned i=0;i<AZFT_HISTORY_CAP;++i){
        AzftEntry *row=&m->history[i];
        if(row->state==AZFT_PUBLISHED&&row->id==id){
            assert(row->kind==AZFT_DXGI_GET_WAITABLE&&row->value==UINT64_C(0x123456789)&&row->recording==9&&row->resolve==1);found=1;
        }
    }
    assert(found);
    puts("PASS: mapped trace, 100000 concurrent calls, ring wrap, outstanding preservation, bounded overflow, latency API result");
    return 0;
}
