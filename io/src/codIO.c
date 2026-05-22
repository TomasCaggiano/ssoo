#include "codIO.h"
#include "protocolIO.h"

#include <stdio.h>
#include <stdint.h>
#include <string.h>
#include <unistd.h>
#include <sys/socket.h>

void iniciar_modulo_io(int fd_kernel, char* tipo_io) {

    printf("Modulo IO iniciado: %s\n", tipo_io);

    while(1) {

        int32_t codigo_operacion;

        int recibido = recv(
            fd_kernel,
            &codigo_operacion,
            sizeof(int32_t),
            MSG_WAITALL
        );

        if(recibido <= 0) {
            printf("Kernel desconectado\n");
            return;
        }

        switch(codigo_operacion) {

            case IO_STDIN:
                ejecutar_stdin(fd_kernel);
                break;

            case IO_STDOUT:
                ejecutar_stdout(fd_kernel);
                break;

            case IO_SLEEP:
                ejecutar_sleep(fd_kernel);
                break;

            default:
                printf("Operacion IO desconocida\n");
                break;
        }
    }
}

void ejecutar_stdin(int fd_kernel) {

    int32_t cantidad_bytes;

    recv(
        fd_kernel,
        &cantidad_bytes,
        sizeof(int32_t),
        MSG_WAITALL
    );

    printf("STDIN solicitado (%d bytes)\n", cantidad_bytes);

    char input_usuario[256];

    printf("Ingrese texto: ");

    fgets(input_usuario, sizeof(input_usuario), stdin);

    // eliminar salto de línea
    input_usuario[strcspn(input_usuario, "\n")] = '\0';

    char resultado[256] = {0};

    // copia hasta cantidad_bytes
    strncpy(resultado, input_usuario, cantidad_bytes);

    send(
        fd_kernel,
        resultado,
        cantidad_bytes,
        0
    );

    printf("STDIN completado\n");
}

void ejecutar_stdout(int fd_kernel) {

    int32_t cantidad_bytes;

    recv(
        fd_kernel,
        &cantidad_bytes,
        sizeof(int32_t),
        MSG_WAITALL
    );

    char buffer[256] = {0};

    recv(
        fd_kernel,
        buffer,
        cantidad_bytes,
        MSG_WAITALL
    );

    printf("STDOUT: %s\n", buffer);

    FILE* log = fopen("io.log", "a");

    if(log != NULL) {

        fprintf(log, "STDOUT: %s\n", buffer);

        fclose(log);
    }

    int32_t ok = 0;

    send(
        fd_kernel,
        &ok,
        sizeof(int32_t),
        0
    );

    printf("STDOUT finalizado\n");
}

void ejecutar_sleep(int fd_kernel) {

    int32_t tiempo_ms;

    recv(
        fd_kernel,
        &tiempo_ms,
        sizeof(int32_t),
        MSG_WAITALL
    );

    printf("SLEEP %d ms\n", tiempo_ms);

    usleep(tiempo_ms * 1000);

    int32_t ok = 0;

    send(
        fd_kernel,
        &ok,
        sizeof(int32_t),
        0
    );

    printf("SLEEP finalizado\n");
}