#include <utils/hello.h>
#include <utils/connect.h>

int main(int argc, char* argv[]) {
    saludar("io");
    int fd_conexion = creaConex("127.0.0.1","4445");
    handC(fd_conexion, MODULO_IO);
    return 0;
}
