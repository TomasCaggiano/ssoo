#include <stdio.h>
#include <stdlib.h>
#include <utils/hello.h>
#include <utils/connect.h>
//#include "io.h"
//#include "protocolo.h"

int main(int argc, char* argv[]) {

    saludar("io");

    if(argc < 3) {

        printf("Uso: ./bin/io [Archivo Config] [Tipo]\n");

        return EXIT_FAILURE;
    }

    char* archivo_config = argv[1];
    char* tipo_io = argv[2];

    printf("Archivo config: %s\n", archivo_config);
    printf("Tipo IO: %s\n", tipo_io);

    int fd_conexion = creaConex("127.0.0.1", "4445");

    if(fd_conexion == -1) {

        printf("Error conectando al Kernel\n");

        return EXIT_FAILURE;
    }

    handC(fd_conexion, MODULO_IO);

    iniciar_modulo_io(fd_conexion, tipo_io);

    return 0;
}