#include "../src/mod_control_policy.h"
#include <assert.h>
#include <stdio.h>
int main(void){
    AzHotkey a,b;AzHotkeyEdge e={0,0,0};
    assert(azhk_parse("F11",&a)&&a.key==0x7a&&a.modifiers==0);
    assert(azhk_parse("Ctrl+Alt+f24",&b)&&b.key==0x87&&b.modifiers==3);
    assert(azhk_parse("Alt+CTRL+F24",&a)&&azhk_same(a,b));
    assert(azhk_parse("None",&a)&&!a.key);
    const char *bad[]={"","F0","F25","F01","F100","W","F10+Ctrl","Ctrl+Ctrl+F10","Ctrl+","Win+F10","F 11","Ctrl++F10"};
    for(unsigned i=0;i<sizeof(bad)/sizeof(*bad);++i)assert(!azhk_parse(bad[i],&a)&&!a.key);
    assert(azhk_parse("Ctrl+F10",&a));
    assert(!azhk_edge(&e,a,1,1,AZHK_CTRL)); // initially held
    assert(!azhk_edge(&e,a,1,1,AZHK_CTRL));
    assert(!azhk_edge(&e,a,1,0,AZHK_CTRL));
    assert(!azhk_edge(&e,a,1,1,AZHK_CTRL|AZHK_SHIFT));
    assert(!azhk_edge(&e,a,1,1,AZHK_CTRL)); // modifier release while held
    assert(!azhk_edge(&e,a,1,0,AZHK_CTRL));
    assert(azhk_edge(&e,a,1,1,AZHK_CTRL));
    assert(!azhk_edge(&e,a,1,1,AZHK_CTRL)); // no repeat
    assert(!azhk_edge(&e,a,0,0,0));
    assert(!azhk_edge(&e,a,0,1,AZHK_CTRL));
    assert(!azhk_edge(&e,a,1,1,AZHK_CTRL)); // regain focus held
    assert(!azhk_edge(&e,a,1,0,0));
    assert(azhk_edge(&e,a,1,1,AZHK_CTRL));
    assert(azmod_fg_request(0,AZMOD_TOGGLE_FG));
    assert(!azmod_fg_request(1,AZMOD_TOGGLE_FG|AZMOD_FG_STATUS));
    assert(azmod_fg_request(1,AZMOD_FG_STATUS));
    assert(!azmod_fg_request(0,AZMOD_FG_STATUS));
    puts("PASS mod hotkey policy: bindings, conflicts, foreground edges, FG request");
    return 0;
}
