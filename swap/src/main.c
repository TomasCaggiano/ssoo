#include <utils/hello.h>
#include <netdb.h>
#include <string.h>
#include <stdio.h>
#include <sys/socket.h>
#include <stdint.h>

int main(int argc, char* argv[]) {
    saludar("swap");
    int err;

    struct addrinfo hints, *server_info;

    memset(&hints, 0, sizeof(hints));
    hints.ai_family = AF_INET;
    hints.ai_socktype = SOCK_STREAM;

    err = getaddrinfo("127.0.0.1", "4444", &hints, &server_info);
    if (err != 0) {
        printf("Error getaddrinfo: %s\n", gai_strerror(err));
        return 1;
    }

    int fd_conexion = socket(server_info->ai_family,
                             server_info->ai_socktype,
                             server_info->ai_protocol);

    if (fd_conexion == -1) {
        perror("socket");
        return 1;
    }

    err = connect(fd_conexion, server_info->ai_addr, server_info->ai_addrlen);
    if (err != 0) {
        perror("connect");
        return 1;
    }


    freeaddrinfo(server_info);

    int32_t handshake = 1;
    int32_t result;

    send(fd_conexion, &handshake, sizeof(int32_t), 0);
    recv(fd_conexion, &result, sizeof(int32_t), MSG_WAITALL);

    if (result == 0) {
        printf("Conexión exitosa\n");
    } else {
        printf("Error en conexión\n");
    }

    return 0;
}
