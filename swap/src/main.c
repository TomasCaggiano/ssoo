#include <utils/hello.h>
#include <sys/socket.h>
#include <unistd.h>
#include <utils/connect.h>
#include <commons/config.h>
#include <commons/log.h>
#include <stdio.h>
#include <stdlib.h>
#include <stdint.h>
t_log* logger;
void inicializar_swap(char* path, int size);

void escribir_bloque(uint32_t numero_bloque, void* buffer);
void leer_bloque(uint32_t numero_bloque, void* buffer);
int block_size_global;

FILE* archivo_swap;

int main(int argc, char* argv[])
{
    saludar("swap");

    if(argc < 2){
        printf("Uso: ./bin/swap <archivo_config>\n");
        return 1;
    }


    t_config* config = config_create(argv[1]);

    if(config == NULL){
        printf("No se pudo abrir el archivo de configuracion\n");
        return 1;
    }


    char* nivel = config_get_string_value(config, "LOG_LEVEL");

    logger = log_create(
        "swap.log",
        "SWAP",
        true,
        log_level_from_string(nivel)
    );


    if(logger == NULL){
        printf("No se pudo crear el logger\n");
        config_destroy(config);
        return 1;
    }


    log_info(logger, "SWAP iniciado");


    int fd_conexion = creaConex("127.0.0.1", "4444");

    if(fd_conexion == -1){
        log_error(logger, "No se pudo conectar con Kernel Memory");
        log_destroy(logger);
        config_destroy(config);
        return 1;
    }

    handC(fd_conexion, MODULO_SWAP);

    log_info(logger, "Handshake exitoso con Kernel Memory");



    char* path = config_get_string_value(config, "SWAP_FILE_PATH");
    int swap_size = config_get_int_value(config, "SWAP_FILE_SIZE");
    int block_size = config_get_int_value(config, "BLOCK_SIZE"); 

    block_size_global = block_size;  

    log_info(logger, "PATH: %s", path);
    log_info(logger, "SWAP_SIZE: %d", swap_size);
    log_info(logger, "BLOCK_SIZE: %d", block_size);

    inicializar_swap(path, swap_size);

    

    // Avisar a Kernel Memory la información del SWAP
    int32_t op = OP_INFO_SWAP;

    send(fd_conexion, &op, sizeof(int32_t), 0);
    send(fd_conexion, &block_size, sizeof(int), 0);
    send(fd_conexion, &swap_size, sizeof(int), 0);

    

    log_info(logger, "Información de SWAP enviada a Kernel Memory");

    while(1){   
    int32_t operacion;

    int r = recv(fd_conexion, &operacion, sizeof(int32_t), MSG_WAITALL);

    if(r <= 0){
        log_warning(logger, "Kernel Memory desconectado");
        break;
    }

    switch(operacion)
    {
        case OP_ESCRIBIR_SWAP:
        {
            uint32_t numero_bloque;

            recv(fd_conexion, &numero_bloque, sizeof(uint32_t), MSG_WAITALL);

            void* buffer = malloc(block_size_global);
            if(buffer == NULL){
          log_error(logger, "No se pudo reservar memoria para buffer");
          break;
            }
            recv(fd_conexion, buffer, block_size_global, MSG_WAITALL);

            escribir_bloque(numero_bloque, buffer);

            int32_t ok = 1;
            send(fd_conexion, &ok, sizeof(int32_t), 0);

            free(buffer);

            break;
        }

        case OP_LEER_SWAP:
        {
            uint32_t numero_bloque;

            recv(fd_conexion, &numero_bloque, sizeof(uint32_t), MSG_WAITALL);

            void* buffer = malloc(block_size_global);
            if(buffer == NULL){
            log_error(logger, "No se pudo reservar memoria para buffer");
            break;
                }           
            leer_bloque(numero_bloque, buffer);

            send(fd_conexion, buffer, block_size_global, 0);

            free(buffer);

            break;
        }

        default:
            log_error(logger, "Operacion desconocida: %d", operacion);
            break;
    }
}

    config_destroy(config);
    fclose(archivo_swap);
    close(fd_conexion);
    log_destroy(logger);
    return 0;
}

void inicializar_swap(char* path, int size)
{
    archivo_swap = fopen(path, "w+b");

    if(archivo_swap == NULL){
        log_error(logger, "Error creando archivo swap");
        exit(EXIT_FAILURE);
    }

    fseek(archivo_swap, size - 1, SEEK_SET);
    fputc('\0', archivo_swap);
    fflush(archivo_swap);

    log_info(logger, "Archivo SWAP creado: %s", path);
    log_info(logger, "Tamaño del SWAP: %d bytes", size);
}

void escribir_bloque(uint32_t numero_bloque, void* buffer)
{
    long offset = numero_bloque * block_size_global;

    fseek(archivo_swap, offset, SEEK_SET);

    size_t escritos = fwrite(buffer, 1, block_size_global, archivo_swap);

    fflush(archivo_swap);

    if(escritos != block_size_global){
        log_error(logger, "Error escribiendo bloque %u", numero_bloque);
        return;
    }

    log_debug(logger, "Escritura del bloque: %u", numero_bloque);
}

void leer_bloque(uint32_t numero_bloque, void* buffer)
{
    long offset = numero_bloque * block_size_global;

    fseek(archivo_swap, offset, SEEK_SET);

    size_t leidos = fread(buffer, 1, block_size_global, archivo_swap);

    if(leidos != block_size_global){
        log_error(logger, "Error leyendo bloque %u", numero_bloque);
        return;
    }

    log_debug(logger, "Lectura del bloque: %u", numero_bloque);
}