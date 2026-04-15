#include <utils/hello.h>
#include <netdb.h>
#include <string.h>
#include <stdio.h>
#include <sys/socket.h>
#include <stdint.h>
#include <commons/log.h>
t_log* logger;


int main(int argc, char* argv[]) {
    saludar("kernel_scheduler");
    int err;

    struct addrinfo hints, *server_info;

    memset(&hints, 0, sizeof(hints));
    hints.ai_family = AF_INET;
    hints.ai_socktype = SOCK_STREAM;
    hints.ai_flags = AI_PASSIVE;

    err = getaddrinfo(NULL, "4444", &hints, &server_info);
    if (err != 0) {
        printf("Error getaddrinfo: %s\n", gai_strerror(err));
        return 1;
    }

    int fd_escucha = socket(server_info->ai_family,
                            server_info->ai_socktype,
                            server_info->ai_protocol);

    if (fd_escucha == -1) {
        perror("socket");
        return 1;
    }

    setsockopt(fd_escucha, SOL_SOCKET, SO_REUSEADDR, &(int){1}, sizeof(int));

    err = bind(fd_escucha, server_info->ai_addr, server_info->ai_addrlen);
    if (err != 0) {
        perror("bind");
        return 1;
    }

    err = listen(fd_escucha, SOMAXCONN);
    if (err != 0) {
        perror("listen");
        return 1;
    }

    freeaddrinfo(server_info);

    printf("Esperando conexiones...\n");

   while (1) {
    int fd_conexion = accept(fd_escucha, NULL, NULL);

    int32_t handshake;
    int32_t resultOk = 0;
    int32_t resultError = -1;

    recv(fd_conexion, &handshake, sizeof(int32_t), MSG_WAITALL);

    if (handshake == 1) {
        send(fd_conexion, &resultOk, sizeof(int32_t), 0);
    } else {
        send(fd_conexion, &resultError, sizeof(int32_t), 0);
    }
    printf("se conecto el cpu");
    //close(fd_conexion); 
   return 0;
}

}
