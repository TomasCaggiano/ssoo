#include <unistd.h>
#include <sys/socket.h>

void atender_sleep(int socket_kernel) {

    int milisegundos;

    recv(socket_kernel, &milisegundos, sizeof(int), 0);

    usleep(milisegundos * 1000);

    int ok = 1;

    send(socket_kernel, &ok, sizeof(int), 0);
}