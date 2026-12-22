#include <sys/syscall.h>
static void puts2(const char *s){ unsigned long n=0; while(s[n])n++; (void)write(2,s,n); }
int main(int argc,char**argv){
    int rc=0;
    for(int i=1;i<argc;i++){
        long r = syscall2(SYS_mkdir,(long)argv[i],0755);
        if(r<0){ puts2("mkdir: failed: "); puts2(argv[i]); puts2("\n"); rc=1; }
    }
    if(argc<2){ puts2("mkdir: missing operand\n"); return 1; }
    return rc;
}
