#define _POSIX_C_SOURCE 200112L

#include <netdb.h>
#include <string.h>
#include <stdio.h>
#include <sys/socket.h>
#include <stdint.h>
#include <unistd.h>
#include <pthread.h>
#include <stdlib.h>

#include "connect.h"


int creaConex(char* ip, char* puerto) {
    int err;
    struct addrinfo hints, *server_info;

    memset(&hints, 0, sizeof(hints));
    hints.ai_family = AF_INET;          
    hints.ai_socktype = SOCK_STREAM;    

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
   
    int32_t result;

 
    if (send(fd_conexion, &modulo, sizeof(int32_t), 0) != sizeof(int32_t)) {
        perror("send handshake");
        close(fd_conexion);
        return;
    }

    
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

}

void* atender_cliente(void* arg) {
    // 1. Recuperar el file descriptor
    int fd_conexion = *(int*) arg;

    // 2. Liberar memoria (muy importante)
    free(arg);

    int32_t handshake;

    // 3. Recibir handshake
    if (recv(fd_conexion, &handshake, sizeof(int32_t), MSG_WAITALL) != sizeof(int32_t)) {
        perror("recv handshake");
        close(fd_conexion);
        return NULL;
    }

    // 4. Procesar el tipo de módulo
    switch(handshake){
        case MODULO_KERNELSCHEDULER:
            printf("Se conecto el Kernel Scheduler\n");
            break;

        case MODULO_CPU:
            printf("Se conecto el CPU\n");
            break;

        case MODULO_MEMORIASTICK:
            printf("Se conecto Memoria Stick\n");
            break;

        case MODULO_SWAP:
            printf("Se conecto Swap\n");
            break;

        case MODULO_IO:
            printf("Se conecto IO\n");
            break;

        default:
            printf("Modulo desconocido (%d)\n", handshake);
            break;
    }

    int32_t resultOK = 0;

    if (send(fd_conexion, &resultOK, sizeof(int32_t), 0) != sizeof(int32_t)) {
        perror("send handshake");
        close(fd_conexion);
        return NULL;
    }

    // 6. Cerrar conexión
    close(fd_conexion);

    return NULL;
}

void handS(int fd_escucha) {
    printf("Servidor escuchando y esperando conexiones...\n");

    while (1) {
        pthread_t thread;

        // 1. Reservar memoria para el socket del cliente
        int *fd_conexion_ptr = malloc(sizeof(int));
        if (fd_conexion_ptr == NULL) {
            perror("malloc");
            continue;
        }

        // 2. Aceptar conexión
        *fd_conexion_ptr = accept(fd_escucha, NULL, NULL);
        if (*fd_conexion_ptr == -1) {
            perror("accept");
            free(fd_conexion_ptr);
            continue;
        }

        printf("Nueva conexión aceptada (fd=%d)\n", *fd_conexion_ptr);

        // 3. Crear thread para atender cliente
        if (pthread_create(&thread, NULL, atender_cliente, fd_conexion_ptr) != 0) {
            perror("pthread_create");
            close(*fd_conexion_ptr);
            free(fd_conexion_ptr);
            continue;
        }

        // 4. Desacoplar thread (no hace falta join)
        pthread_detach(thread);
    }
}