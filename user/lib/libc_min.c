#include <stddef.h>
#include <stdint.h>
#include <stdarg.h>
#include <sys/syscall.h>

int errno = 0;

size_t strlen(const char *s) { size_t n=0; while(s && s[n]) n++; return n; }
int strcmp(const char *a, const char *b){ while(*a && *a==*b){a++;b++;} return (unsigned char)*a - (unsigned char)*b; }
int strncmp(const char *a, const char *b, size_t n){ for(size_t i=0;i<n;i++){ unsigned char ca=a[i], cb=b[i]; if(ca!=cb||!ca) return ca-cb; } return 0; }
char *strcpy(char *d, const char *s){ char *r=d; while((*d++=*s++)); return r; }
char *strncpy(char *d, const char *s, size_t n){ size_t i=0; for(; i<n && s[i]; i++) d[i]=s[i]; for(; i<n; i++) d[i]=0; return d; }
char *strchr(const char *s, int c){ while(*s){ if(*s==(char)c) return (char*)s; s++; } return c==0?(char*)s:NULL; }
int memcmp(const void *a, const void *b, size_t n){ const unsigned char *p=a,*q=b; for(size_t i=0;i<n;i++) if(p[i]!=q[i]) return p[i]-q[i]; return 0; }
void *memcpy(void *d, const void *s, size_t n){ unsigned char *p=d; const unsigned char *q=s; for(size_t i=0;i<n;i++) p[i]=q[i]; return d; }
void *memmove(void *d, const void *s, size_t n){ unsigned char *p=d; const unsigned char *q=s; if(p<q){ for(size_t i=0;i<n;i++) p[i]=q[i]; } else if(p>q){ for(size_t i=n;i>0;i--) p[i-1]=q[i-1]; } return d; }
void *memset(void *d, int c, size_t n){ unsigned char *p=d; for(size_t i=0;i<n;i++) p[i]=(unsigned char)c; return d; }

static char env_store[32][128];
static int env_count = 0;
static char **g_envp = 0;

void __libc_init(int argc, char **argv, char **envp) {
    (void)argc; (void)argv;
    g_envp = envp;
    env_count = 0;
    if(envp){
        for(int i=0; envp[i] && i<32; i++){
            size_t j=0; while(envp[i][j] && j<127){ env_store[i][j]=envp[i][j]; j++; }
            env_store[i][j]=0; env_count++;
        }
    }
}


char *getenv(const char *name){
    if(!name) return NULL;
    size_t n=strlen(name);
    for(int i=0;i<env_count;i++){
        if(strncmp(env_store[i], name, n)==0 && env_store[i][n]=='=') return env_store[i]+n+1;
    }
    if(g_envp){
        for(int i=0; g_envp[i]; i++){
            if(strncmp(g_envp[i], name, n)==0 && g_envp[i][n]=='=') return g_envp[i]+n+1;
        }
    }
    return NULL;
}
int setenv(const char *name, const char *value, int overwrite){
    if(!name||!value) return -1;
    size_t n=strlen(name);
    for(int i=0;i<env_count;i++){
        if(strncmp(env_store[i], name, n)==0 && env_store[i][n]=='='){
            if(!overwrite) return 0;
            size_t j=0; while(name[j] && j<126){ env_store[i][j]=name[j]; j++; }
            env_store[i][j++]='='; size_t v=0; while(value[v] && j<127){ env_store[i][j++]=value[v++]; } env_store[i][j]=0; return 0;
        }
    }
    if(env_count >= 16) return -1;
    size_t j=0; while(name[j] && j<126){ env_store[env_count][j]=name[j]; j++; }
    env_store[env_count][j++]='='; size_t v=0; while(value[v] && j<127){ env_store[env_count][j++]=value[v++]; } env_store[env_count][j]=0; env_count++; return 0;
}
int putenv(char *s){
    if(!s) return -1;
    char *eq=strchr(s,'='); if(!eq) return -1;
    char name[64]; size_t n=(size_t)(eq-s); if(n>=sizeof(name)) n=sizeof(name)-1; memcpy(name,s,n); name[n]=0;
    return setenv(name, eq+1, 1);
}

static void outc(char *buf, size_t size, size_t *pos, char c){ if(*pos+1 < size) buf[*pos]=c; (*pos)++; }
static void outs(char *buf, size_t size, size_t *pos, const char *s){ if(!s) s="(null)"; while(*s) outc(buf,size,pos,*s++); }
static void outnum(char *buf, size_t size, size_t *pos, unsigned long v, unsigned base, int neg){
    char tmp[32]; int i=0; if(neg){ outc(buf,size,pos,'-'); }
    if(v==0) tmp[i++]='0'; while(v && i<32){ unsigned d=v%base; tmp[i++]=(char)(d<10?'0'+d:'a'+(d-10)); v/=base; }
    while(i--) outc(buf,size,pos,tmp[i]);
}
int vsnprintf(char *buf, size_t size, const char *fmt, va_list ap){
    size_t pos=0; if(!size) return 0;
    for(size_t i=0; fmt[i]; i++){
        if(fmt[i] != '%'){ outc(buf,size,&pos,fmt[i]); continue; }
        i++; char spec=fmt[i]; if(!spec) break;
        if(spec=='s') outs(buf,size,&pos,va_arg(ap,const char*));
        else if(spec=='c'){ char c=(char)va_arg(ap,int); outc(buf,size,&pos,c); }
        else if(spec=='d' || spec=='i'){ long v=va_arg(ap,long); unsigned long uv = v<0?(unsigned long)(-v):(unsigned long)v; outnum(buf,size,&pos,uv,10,v<0); }
        else if(spec=='u'){ unsigned long v=va_arg(ap,unsigned long); outnum(buf,size,&pos,v,10,0); }
        else if(spec=='x' || spec=='p'){ unsigned long v=va_arg(ap,unsigned long); outnum(buf,size,&pos,v,16,0); }
        else if(spec=='%') outc(buf,size,&pos,'%');
        else { outc(buf,size,&pos,'%'); outc(buf,size,&pos,spec); }
    }
    if(size){ size_t term = pos < size-1 ? pos : size-1; buf[term]=0; }
    return (int)pos;
}
int snprintf(char *buf, size_t size, const char *fmt, ...){ va_list ap; va_start(ap,fmt); int r=vsnprintf(buf,size,fmt,ap); va_end(ap); return r; }
int printf(const char *fmt, ...){ char buf[512]; va_list ap; va_start(ap,fmt); int r=vsnprintf(buf,sizeof(buf),fmt,ap); va_end(ap); size_t n=strlen(buf); if(n) (void)write(1,buf,n); return r; }

/* Minimal sbrk-backed allocator (no free). */
static void *brk_cur(void){ return brk(0); }
void *malloc(size_t n){
    if(n==0) n=1; n=(n+15)&~(size_t)15;
    char *cur = (char*)brk_cur(); if(!cur) return NULL;
    char *next = cur + n;
    if(brk(next) != next) return NULL;
    return cur;
}
void free(void *p){ (void)p; }
void *calloc(size_t n,size_t sz){ size_t t=n*sz; void *p=malloc(t); if(p) memset(p,0,t); return p; }
void *realloc(void *p,size_t n){ if(!p) return malloc(n); void *q=malloc(n); if(q) memcpy(q,p,n); return q; }

long mmap(void *addr, unsigned long len, int prot, int flags, int fd, unsigned long off){
    return syscall6(SYS_mmap, (long)addr, (long)len, (long)prot, (long)flags, (long)fd, (long)off);
}
long munmap(void *addr, unsigned long len){
    return syscall2(SYS_munmap, (long)addr, (long)len);
}
