#include <sys/syscall.h>
int main(int argc,char**argv){
    int rc=0;
    for(int i=1;i<argc;i++){
        long fd = open(argv[i], O_CREAT|O_WRONLY, 0644);
        if(fd < 0){ rc=1; continue; }
        close((int)fd);
    }
    return rc;
}
