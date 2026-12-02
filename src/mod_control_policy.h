#ifndef AZ_MOD_CONTROL_POLICY_H
#define AZ_MOD_CONTROL_POLICY_H
/* Shared input policy: portable, no Win32 or SDK dependencies. */
enum { AZHK_CTRL=1, AZHK_ALT=2, AZHK_SHIFT=4, AZHK_WIN=8 };
enum { AZMOD_TOGGLE_FG=1, AZMOD_FG_STATUS=2 };
typedef struct { unsigned key, modifiers; } AzHotkey;
typedef struct { int initialized, foreground, down; } AzHotkeyEdge;
static inline char azhk_lower(char c){return c>='A'&&c<='Z'?(char)(c+'a'-'A'):c;}
static inline int azhk_eq(const char *p,unsigned n,const char *q){
    unsigned i=0;
    for(;i<n&&q[i];++i)if(azhk_lower(p[i])!=q[i])return 0;
    return i==n&&!q[i];
}
static inline int azhk_parse(const char *s,AzHotkey *out){
    AzHotkey b={0,0};
    *out=b;
    if(!s||!*s)return 0;
    const char *p=s;
    unsigned n=0;while(p[n])++n;
    if(azhk_eq(p,n,"none"))return 1;
    while(*p){
        n=0;while(p[n]&&p[n]!='+')++n;
        if(!n)return 0;
        if(p[n]=='+'){
            unsigned m=azhk_eq(p,n,"ctrl")?AZHK_CTRL:azhk_eq(p,n,"alt")?AZHK_ALT:azhk_eq(p,n,"shift")?AZHK_SHIFT:0;
            if(!m||(b.modifiers&m))return 0;
            b.modifiers|=m;p+=n+1;continue;
        }
        if(n<2||n>3||azhk_lower(p[0])!='f'||p[1]<'1'||p[1]>'9')return 0;
        unsigned f=(unsigned)(p[1]-'0');
        if(n==3){if(p[2]<'0'||p[2]>'9')return 0;f=f*10+(unsigned)(p[2]-'0');}
        if(f<1||f>24)return 0;
        b.key=0x70u+f-1u;*out=b;return 1;
    }
    return 0;
}
static inline int azhk_same(AzHotkey a,AzHotkey b){
    return a.key&&a.key==b.key&&a.modifiers==b.modifiers;
}
static inline int azhk_edge(AzHotkeyEdge *s,AzHotkey key,int foreground,int key_down,unsigned modifiers){
    const int down=key.key&&key_down;
    // Modifier changes while the primary key is held do not fire another action.
    const int fire=s->initialized&&s->foreground&&foreground&&down&&!s->down&&modifiers==key.modifiers;
    s->initialized=1;s->foreground=foreground;s->down=down;
    return fire;
}
static inline int azmod_fg_request(int requested,unsigned actions){
    return (actions&AZMOD_TOGGLE_FG)?!requested:!!requested;
}
#endif
