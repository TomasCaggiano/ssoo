#include <stdio.h>
#include <stdlib.h>
#include <sys/socket.h>

void atender_stdout(int socket_kernel) {

    int size;

    recv(socket_kernel, &size, sizeof(int), 0);

    char* buffer = malloc(size + 1);

    recv(socket_kernel, buffer, size, 0);

    buffer[size] = '\0';

    printf("[STDOUT]: %s\n", buffer);

    FILE* log = fopen("io.log", "a");

    fprintf(log, "[STDOUT]: %s\n", buffer);

    fclose(log);

    int ok = 1;

    send(socket_kernel, &ok, sizeof(int), 0);

    free(buffer);
}