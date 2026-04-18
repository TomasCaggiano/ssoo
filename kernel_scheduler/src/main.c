#include <utils/hello.h>
#include <utils/connect.h>


int main(int argc, char* argv[]) {
    saludar("kernel_scheduler");
    int fd_memory = creaConex("127.0.0.1", "4444");
    handC(fd_memory, MODULO_KERNELSCHEDULER);
    int fd_escucha = inicServ("4445");
    handS(fd_escucha);
    
    //close(fd_escucha); 
   return 0;
}

