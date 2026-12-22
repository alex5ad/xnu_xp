#include <sys/syscall.h>
static void puts2(const char *s){ unsigned long n=0; while(s[n])n++; (void)write(2,s,n); }
int main(int argc,char**argv){
    int rc=0;
    for(int i=1;i<argc;i++){
        long r = syscall1(SYS_unlink,(long)argv[i]);
        if(r<0){ puts2("rm: failed: "); puts2(argv[i]); puts2("\n"); rc=1; }
    }
    if(argc<2){ puts2("rm: missing operand\n"); return 1; }
    return rc;
}
