#include <utils/hello.h>
#include <utils/connect.h>

int main(int argc, char* argv[]) {
    saludar("swap");
    int fd_conexion = creaConex("127.0.0.1","4444");
    handC(fd_conexion, MODULO_SWAP);
    return 0;
}
