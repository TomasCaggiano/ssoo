#include <utils/hello.h>
#include <utils/connect.h>

int main(int argc, char* argv[]) {
    saludar("cpu");
    int fd_stick = creaConex("127.0.0.1","4446");
    int fd_scheduler = creaConex("127.0.0.2", "4445");
    int fd_memory = creaConex("127.0.0.3", "4444");
    printf("Preparo la manito\n");
    handC(fd_stick);
    handC(fd_scheduler);
    handC(fd_memory);
    return 0;
}
