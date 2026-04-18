#include <netdb.h>
#include <string.h>
#include <stdio.h>
#include <sys/socket.h>
#include <stdint.h>
#include <unistd.h>
#include <errno.h>
#include "connect.h"
int creaConex(char* ip, char* puerto) {
    int err;
    struct addrinfo hints, *server_info;

    memset(&hints, 0, sizeof(hints));
    hints.ai_family = AF_INET;          // IPv4
    hints.ai_socktype = SOCK_STREAM;    // TCP

    err = getaddrinfo(ip, puerto, &hints, &server_info);
    if (err != 0) {
        fprintf(stderr, "Error getaddrinfo: %s\n", gai_strerror(err));
        return -1;
    }

    int fd_conexion = socket(server_info->ai_family,
                             server_info->ai_socktype,
                             server_info->ai_protocol);
    if (fd_conexion == -1) {
        perror("socket");
        freeaddrinfo(server_info);
        return -1;
    }

    err = connect(fd_conexion, server_info->ai_addr, server_info->ai_addrlen);
    if (err != 0) {
        perror("connect");
        close(fd_conexion);
        freeaddrinfo(server_info);
        return -1;
    }

    freeaddrinfo(server_info);
    return fd_conexion;
}

int inicServ(char* puerto) {
    int err;
    struct addrinfo hints, *server_info;

    memset(&hints, 0, sizeof(hints));
    hints.ai_family = AF_INET;          
    hints.ai_socktype = SOCK_STREAM;    
    hints.ai_flags = AI_PASSIVE;        

    err = getaddrinfo(NULL, puerto, &hints, &server_info);
    if (err != 0) {
        fprintf(stderr, "Error getaddrinfo: %s\n", gai_strerror(err));
        return -1;
    }

    int fd_escucha = socket(server_info->ai_family,
                            server_info->ai_socktype,
                            server_info->ai_protocol);
    if (fd_escucha == -1) {
        perror("socket");
        freeaddrinfo(server_info);
        return -1;
    }

    if (setsockopt(fd_escucha, SOL_SOCKET, SO_REUSEADDR, &(int){1}, sizeof(int)) != 0) {
        perror("setsockopt");
        close(fd_escucha);
        freeaddrinfo(server_info);
        return -1;
    }

    err = bind(fd_escucha, server_info->ai_addr, server_info->ai_addrlen);
    if (err != 0) {
        perror("bind");
        close(fd_escucha);
        freeaddrinfo(server_info);
        return -1;
    }

    err = listen(fd_escucha, SOMAXCONN);
    if (err != 0) {
        perror("listen");
        close(fd_escucha);
        freeaddrinfo(server_info);
        return -1;
    }

    freeaddrinfo(server_info);
    printf("Servidor escuchando en puerto %s...\n", puerto);
    return fd_escucha;
}

void handC(int fd_conexion, int32_t modulo) {
    //int32_t handshake = 1;
    int32_t result;

    // Cliente envía handshake
    if (send(fd_conexion, &modulo, sizeof(int32_t), 0) != sizeof(int32_t)) {
        perror("send handshake");
        close(fd_conexion);
        return;
    }

    // Cliente recibe respuesta del servidor
    if (recv(fd_conexion, &result, sizeof(int32_t), MSG_WAITALL) != sizeof(int32_t)) {
        perror("recv handshake");
        close(fd_conexion);
        return;
    }

    if (result == 0) {
        printf("Conexión exitosa\n");
    } else {
        printf("Error en conexión\n");
    }

    close(fd_conexion);
}

void handS(int fd_escucha) {
    printf("Servidor escuchando y esperando conexiones...\n"); 
    while (1) {
        int fd_conexion = accept(fd_escucha, NULL, NULL);
        if (fd_conexion == -1) {
            perror("accept");
            continue;
        }

        //printf("¡Cliente conectado!\n");  

        int32_t handshake;
        //int32_t resultOk = 0;
        //int32_t resultError = -1;

        // Servidor recibe handshake
        if (recv(fd_conexion, &handshake, sizeof(int32_t), MSG_WAITALL) != sizeof(int32_t)) {
            perror("recv handshake");
            close(fd_conexion);
            continue;
        }
        switch(handshake){
            case MODULO_KERNELSCHEDULER:
            printf("se conecto el kernel scheduler \n");
            break;
            case MODULO_CPU:
            printf("se conecto el CPU \n");
            break;
            case MODULO_MEMORIASTICK:
            printf("se conecto el MEMORIA STICK \n");
            break;
            case MODULO_SWAP:
            printf("se conecto el SWAP \n");
            break;
            case MODULO_IO:
            printf("se conecto el IO \n");
            break;
            default:
            printf("modulo desconocido \n");
            break;

        }
        // Servidor responde según el handshake
        //if (handshake == 1) {
        //    send(fd_conexion, &resultOk, sizeof(int32_t), 0);
        //} else {
        //    send(fd_conexion, &resultError, sizeof(int32_t), 0);
        //}
        int32_t resultOK = 0;
        send(fd_conexion, &resultOK, sizeof(int32_t), 0);
        close(fd_conexion);
    }
}