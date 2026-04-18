#include <utils/hello.h>
#include <utils/connect.h>

int main(int argc, char* argv[]) {
    saludar("cpu");
    int fd_stick = creaConex("127.0.0.1","4446");
    int fd_scheduler = creaConex("127.0.0.1", "4445");
    int fd_memory = creaConex("127.0.0.1", "4444");
    printf("Preparo la manito\n");
    handC(fd_stick, MODULO_CPU);
    handC(fd_scheduler, MODULO_CPU);
    handC(fd_memory, MODULO_CPU);
    return 0;
}
