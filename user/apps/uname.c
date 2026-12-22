#include <sys/syscall.h>
struct uts { char sysname[65]; char nodename[65]; char release[65]; char version[65]; char machine[65]; char domain[65]; };
int main(void){ struct uts u; if(syscall1(SYS_uname,(long)&u)<0) return 1; printf("%s %s %s %s %s\n", u.sysname,u.nodename,u.release,u.version,u.machine); return 0; }
