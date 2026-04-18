#include <utils/hello.h>
#include <utils/connect.h>

int main(int argc, char* argv[]) {
    saludar("memory_stick");
    int fd_memory = creaConex("127.0.0.1","4444");
    handC(fd_memory, MODULO_MEMORIASTICK);
    int fd_escucha = inicServ("4446");
    handS(fd_escucha);
    return 0;
}
