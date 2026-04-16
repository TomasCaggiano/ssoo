#include <utils/hello.h>
#include <utils/connect.h>

int main(int argc, char* argv[]) {
    saludar("kernel_memory");
    int fd_escucha = inicServ("4444");
    handS(fd_escucha);
   return 0;
}

