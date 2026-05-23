#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "codIO.h"
#include <utils/hello.h>
#include <utils/connect.h>

//#include "io.h"
//#include "protocolo.h"


tipo_io obtener_tipo(char* argumento) {

    if(strcmp(argumento, "STDIN") == 0)
        return IO_STDIN;

    if(strcmp(argumento, "STDOUT") == 0)
        return IO_STDOUT;

    if(strcmp(argumento, "SLEEP") == 0)
        return IO_SLEEP;

    printf("Tipo IO invalido\n");
    exit(EXIT_FAILURE);
}

int main(int argc, char* argv[]) {

    if(argc < 3) {
        printf("Uso: ./io [STDIN|STDOUT|SLEEP]\n");
        return EXIT_FAILURE;
    }

    saludar("io");

    tipo_io tipo = obtener_tipo(argv[2]);

    int fd_conexion = creaConex("127.0.0.1","4445");

    handC(fd_conexion, MODULO_IO);

    iniciar_io(fd_conexion, tipo);

    return 0;
}