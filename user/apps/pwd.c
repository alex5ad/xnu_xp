#include <sys/syscall.h>
int main(void){ char buf[256]; long r=syscall2(SYS_getcwd,(long)buf,(long)sizeof(buf)); if(r<0) return 1; write(1,buf,strlen(buf)); write(1,"\n",1); return 0; }
