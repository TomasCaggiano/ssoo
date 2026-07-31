#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "codIO.h"
#include <utils/hello.h>
#include <utils/connect.h>
#include <commons/log.h>
#include <commons/config.h>

t_log* logger;

tipo_io obtener_tipo(char* argumento) {

    if(strcmp(argumento, "STDIN") == 0)
        return IO_STDIN;

    if(strcmp(argumento, "STDOUT") == 0)
        return IO_STDOUT;

    if(strcmp(argumento, "SLEEP") == 0)
        return IO_SLEEP;

    log_error(logger, "Tipo IO invalido: %s", argumento);
    exit(EXIT_FAILURE);
}

int main(int argc, char* argv[]) {

    if(argc < 3) {
        printf("Uso: ./io [STDIN|STDOUT|SLEEP] [Archivo Config]\n");
        printf("Ejemplo: ./io STDOUT io.config\n");
        return EXIT_FAILURE;
    }

    saludar("io");

    t_config* config = config_create(argv[1]);
    t_log_level nivel = LOG_LEVEL_INFO;

    if (config != NULL && config_has_property(config, "LOG_LEVEL")) {
        char* lvl = config_get_string_value(config, "LOG_LEVEL");
        if (strcmp(lvl, "DEBUG") == 0)   nivel = LOG_LEVEL_DEBUG;
        if (strcmp(lvl, "WARNING") == 0) nivel = LOG_LEVEL_WARNING;
        if (strcmp(lvl, "ERROR") == 0)   nivel = LOG_LEVEL_ERROR;
        if (strcmp(lvl, "TRACE") == 0)   nivel = LOG_LEVEL_TRACE;
    }

    if (config != NULL) config_destroy(config);

    logger = log_create("io.log", "io", true, nivel);

    if (logger == NULL) {
        printf("No se pudo crear el logger\n");
        return EXIT_FAILURE;
    }

    tipo_io tipo = obtener_tipo(argv[2]);

    int fd_conexion = creaConex(IP_SCHEDULER, "4445");

    handC(fd_conexion, MODULO_IO);

    log_info(logger, "## Conectado a Kernel Scheduler");   // <-- log obligatorio que faltaba

    iniciar_io(fd_conexion, tipo, logger);

    log_destroy(logger);

    return 0;
}