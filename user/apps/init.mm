extern "C" {
    long write(int fd, const void *buf, unsigned long len);
    void exit(int status);
    int getpid(void);
    unsigned long strlen(const char *s);
    long execve(const char *path, char *const argv[], char *const envp[]);
    long syscall1(long n, long a1);
    long syscall2(long n, long a1, long a2);
    long syscall3(long n, long a1, long a2, long a3);
    long syscall4(long n, long a1, long a2, long a3, long a4);
    long read(int fd, void *buf, unsigned long len);
    long open(const char *path, int flags, int mode);
    int close(int fd);
}

#define SYS_clone 56
#define SYS_wait4 61
#define SYS_open 2
#define SYS_close 3
#define SYS_read 0
#define SYS_nanosleep 35
#define SYS_kill 62
#define SYS_rt_sigaction 13
#define SIGCHLD 17
#define SIGTERM 15
#define SIGHUP 1
#define WNOHANG 1
#define O_RDONLY 0

struct timespec { long tv_sec; long tv_nsec; };
struct sigaction64 { unsigned long sa_handler; unsigned long sa_flags; unsigned long sa_restorer; unsigned long sa_mask; };

static volatile int g_got_sighup = 0;
static volatile int g_got_sigterm = 0;

static void sighandler(int sig){
    if(sig==SIGHUP) g_got_sighup = 1;
    if(sig==SIGTERM) g_got_sigterm = 1;
}

static void puts1(const char *s) { (void)write(1, s, strlen(s)); }
static void put_hex(unsigned long v) {
    char buf[19]; buf[0]='0'; buf[1]='x';
    for(int i=0;i<16;i++){ int sh=(15-i)*4; unsigned long nib=(v>>sh)&0xFULL; buf[2+i]=(char)(nib<10?'0'+nib:'a'+(nib-10)); }
    buf[18]=0; puts1(buf);
}
static int streq(const char*a,const char*b){ while(*a&&*a==*b){a++;b++;} return *a==*b; }

static long do_fork(void) { return syscall1(SYS_clone, SIGCHLD); }
static long do_wait4(long pid, int *status, int options, void *rusage) { return syscall4(SYS_wait4, pid, (long)status, options, (long)rusage); }

enum SvcRestart { RESTART_NEVER = 0, RESTART_ALWAYS = 1, RESTART_ON_FAIL = 2 };
enum SvcState   { SVC_STOPPED = 0, SVC_RUNNING = 1, SVC_DONE = 2, SVC_FAILED = 3 };

struct Service {
    char name[32];
    char path[64];
    char *argv[4];
    char argv0[64];
    SvcRestart restart;
    SvcState state;
    long pid;
    int restarts;
    int max_restarts;
    char depends[32];
    int stop_requested;
};

class ServiceManager {
public:
    Service svcs[8];
    int count;
    char *default_env[4];

    ServiceManager(): count(0) {
        default_env[0]=(char*)"PATH=/bin"; default_env[1]=(char*)"HOME=/"; default_env[2]=(char*)"TERM=ansi"; default_env[3]=0;
        for(int i=0;i<8;i++){ svcs[i].name[0]=0; svcs[i].path[0]=0; svcs[i].pid=-1; svcs[i].state=SVC_STOPPED; svcs[i].restarts=0; svcs[i].max_restarts=5; svcs[i].depends[0]=0; svcs[i].stop_requested=0; }
    }

    Service* add(const char*name,const char*path,SvcRestart restart,const char*dep=0){
        if(count>=8) return 0;
        Service *s=&svcs[count++]; 
        int i=0; for(;name[i]&&i<31;i++) s->name[i]=name[i]; s->name[i]=0;
        i=0; for(;path[i]&&i<63;i++) { s->path[i]=path[i]; s->argv0[i]=path[i]; } s->path[i]=0; s->argv0[i]=0;
        s->argv[0]=s->argv0; s->argv[1]=0; s->restart=restart; s->state=SVC_STOPPED; s->pid=-1; s->restarts=0; s->max_restarts=5; s->stop_requested=0;
        s->depends[0]=0; if(dep){ int j=0; for(;dep[j]&&j<31;j++) s->depends[j]=dep[j]; s->depends[j]=0; }
        return s;
    }

    Service* find(const char*name){ for(int i=0;i<count;i++) if(streq(svcs[i].name,name)) return &svcs[i]; return 0; }
    Service* find_by_pid(long pid){ for(int i=0;i<count;i++) if(svcs[i].pid==pid && svcs[i].state==SVC_RUNNING) return &svcs[i]; return 0; }

    bool dep_ok(Service*s){
        if(!s->depends[0]) return true;
        Service*d=find(s->depends);
        if(!d) return true;
        return d->state==SVC_RUNNING || d->state==SVC_DONE;
    }

    int start(Service *s){
        if(!s || s->state==SVC_RUNNING) return 0;
        if(!dep_ok(s)){ puts1("[init] dep not ready for "); puts1(s->name); puts1("\n"); return -1; }
        s->stop_requested=0;
        long pid=do_fork();
        if(pid<0){ puts1("[init] fork failed for "); puts1(s->name); puts1("\n"); s->state=SVC_FAILED; return -1; }
        if(pid==0){ (void)execve(s->path,s->argv,default_env); puts1("[init] exec failed: "); puts1(s->path); puts1("\n"); exit(127); }
        s->pid=pid; s->state=SVC_RUNNING;
        puts1("[init] started "); puts1(s->name); puts1(" pid="); put_hex((unsigned long)pid); puts1("\n");
        return 0;
    }

    void stop(Service*s){
        if(!s || s->state!=SVC_RUNNING) return;
        s->stop_requested=1;
        syscall2(SYS_kill, s->pid, SIGTERM);
        puts1("[init] stopping "); puts1(s->name); puts1("\n");
    }

    void on_exit(Service*s,int status){
        s->pid=-1; int ok=(status==0);
        puts1("[init] service "); puts1(s->name); puts1(ok?" exited ok":" exited status="); if(!ok) put_hex((unsigned long)(unsigned int)status); puts1("\n");
        if(s->stop_requested){ s->state=SVC_STOPPED; s->stop_requested=0; return; }
        if(s->restart==RESTART_ALWAYS){ if(s->max_restarts==0 || s->restarts < s->max_restarts){ s->restarts++; start(s); return; } }
        else if(s->restart==RESTART_ON_FAIL && !ok){ if(s->max_restarts==0 || s->restarts < s->max_restarts){ s->restarts++; start(s); return; } }
        s->state = ok?SVC_DONE:SVC_FAILED;
    }

    void reap_once(int options){
        int st=0; long pid=do_wait4(-1,&st,options,0); if(pid<=0) return;
        Service*s=find_by_pid(pid);
        if(s) on_exit(s,st); else { puts1("[init] reaped stray pid="); put_hex((unsigned long)pid); puts1("\n"); }
    }
    void reap_all_blocking_oneshot(Service*oneshot){ while(oneshot->state==SVC_RUNNING) reap_once(0); }

    void start_dependents(){
        for(int i=0;i<count;i++) if(svcs[i].state==SVC_STOPPED && svcs[i].depends[0]) if(dep_ok(&svcs[i])) start(&svcs[i]);
    }

    void supervise_loop(){
        for(;;){
            reap_once(0);
            if(g_got_sigterm){ g_got_sigterm=0; puts1("[init] SIGTERM: stopping services\n"); for(int i=count-1;i>=0;i--) stop(&svcs[i]); }
            if(g_got_sighup){ g_got_sighup=0; puts1("[init] SIGHUP: reload/restart respawn services\n"); for(int i=0;i<count;i++) if(svcs[i].restart==RESTART_ALWAYS && svcs[i].state!=SVC_RUNNING) { svcs[i].restarts=0; start(&svcs[i]); } }
            start_dependents();
            int any=0; for(int i=0;i<count;i++) if(svcs[i].state==SVC_RUNNING) any=1;
            if(!any){ struct timespec ts; ts.tv_sec=1; ts.tv_nsec=0; syscall2(SYS_nanosleep,(long)&ts,0); reap_once(WNOHANG); }
        }
    }
};

static int file_exists(const char *path){ long fd=syscall3(SYS_open,(long)path,O_RDONLY,0); if(fd>=0){ syscall1(SYS_close,fd); return 1; } return 0; }

extern "C" void __sig_restorer(void);
__asm__(
#if defined(__aarch64__)
    ".global __sig_restorer\n"
    "__sig_restorer:\n"
    "    mov x8, #139\n"   /* SYS_rt_sigreturn */
    "    svc #0\n"
#else
    ".global __sig_restorer\n"
    "__sig_restorer:\n"
    "    mov $15, %rax\n" /* SYS_rt_sigreturn */
    "    syscall\n"
#endif
);

static void install_handlers(){
    struct sigaction64 sa;
    sa.sa_handler=(unsigned long)(void*)sighandler;
    sa.sa_flags=0x04000000UL; /* SA_RESTORER */
    sa.sa_restorer=(unsigned long)(void*)__sig_restorer;
    sa.sa_mask=0;
    syscall4(SYS_rt_sigaction, SIGHUP, (long)&sa, 0, 8);
    syscall4(SYS_rt_sigaction, SIGTERM, (long)&sa, 0, 8);
    syscall4(SYS_rt_sigaction, SIGCHLD, (long)&sa, 0, 8);
}

static void parse_init_rc(ServiceManager &sm){
    long fd=syscall3(SYS_open,(long)"/etc/init.rc",O_RDONLY,0);
    if(fd<0) return;
    char buf[512]; long n=read((int)fd,buf,sizeof(buf)-1); close((int)fd);
    if(n<=0) return; buf[n]=0;
    puts1("[init] loading /etc/init.rc\n");
    /* very small parser: lines: service name path oneshot|respawn [dep] */
    char *p=buf;
    while(*p){
        while(*p==' '||*p=='\t'||*p=='\n'||*p=='\r') p++;
        if(!*p) break;
        if(*p=='#'){ while(*p && *p!='\n') p++; continue; }
        char tok[5][64]; int t=0; for(int i=0;i<5;i++) tok[i][0]=0;
        while(*p && *p!='\n' && *p!='\r' && t<5){
            int k=0; while(*p && *p!=' '&&*p!='\t'&&*p!='\n'&&*p!='\r' && k<63) tok[t][k++]=*p++;
            tok[t][k]=0; t++; while(*p==' '||*p=='\t') p++;
        }
        if(t>=3 && streq(tok[0],"service")){
            SvcRestart r = streq(tok[3],"respawn")?RESTART_ALWAYS:(streq(tok[3],"onfail")?RESTART_ON_FAIL:RESTART_NEVER);
            sm.add(tok[1], tok[2], r, t>=5?tok[4]:0);
        }
        while(*p && *p!='\n') p++;
    }
}

extern "C" int main(int argc, char **argv) {
    (void)argc; (void)argv;
    puts1("[init] xnu_xp ObjC++ init/service-manager pid=");
    put_hex((unsigned long)(unsigned int)getpid());
    puts1("\n");

    install_handlers();
    ServiceManager sm;

    int interactive = file_exists("/etc/interactive");
    bool loaded_rc = file_exists("/etc/init.rc");
    if(loaded_rc) {
        parse_init_rc(sm);
    }
    if(sm.count==0){
        /* default services */
        Service *selftest = sm.add("selftest","/bin/abi_test",RESTART_NEVER,0);
        sm.add("shell","/bin/sh",RESTART_ALWAYS, selftest?"selftest":0);
    }

    if(!interactive){
        Service *selftest = sm.find("selftest");
        if(selftest && selftest->state==SVC_STOPPED){ sm.start(selftest); sm.reap_all_blocking_oneshot(selftest); }
    } else {
        puts1("[init] interactive mode (skipping selftest)\n");
    }

    for(int i=0;i<sm.count;i++){
        if(!streq(sm.svcs[i].name,"selftest") && sm.svcs[i].state==SVC_STOPPED) sm.start(&sm.svcs[i]);
    }
    sm.supervise_loop();
    return 0;
}
