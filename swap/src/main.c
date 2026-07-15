#include <utils/hello.h>
#include <sys/socket.h>
#include <unistd.h>
#include <utils/connect.h>
#include <commons/config.h>

#include <stdio.h>
#include <stdlib.h>
#include <stdint.h>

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

    int fd_conexion = creaConex("127.0.0.1", "4444");

    if(fd_conexion == -1){
        printf("No se pudo conectar con Kernel Memory\n");
        return 1;
    }

    handC(fd_conexion, MODULO_SWAP);

    printf("Handshake exitoso\n");

    t_config* config = config_create(argv[1]);

    if(config == NULL){
        printf("No se pudo abrir el archivo de configuracion\n");
        return 1;
    }

    char* path = config_get_string_value(config, "SWAP_FILE_PATH");
    int swap_size = config_get_int_value(config, "SWAP_FILE_SIZE");
    int block_size = config_get_int_value(config, "BLOCK_SIZE"); 

    block_size_global = block_size;  

    printf("PATH: %s\n", path);
    printf("SWAP_SIZE: %d\n", swap_size);
    printf("BLOCK_SIZE: %d\n", block_size);

    inicializar_swap(path, swap_size);

    

    // Avisar a Kernel Memory la información del SWAP
    int32_t op = OP_INFO_SWAP;

    send(fd_conexion, &op, sizeof(int32_t), 0);
    send(fd_conexion, &block_size, sizeof(int), 0);
    send(fd_conexion, &swap_size, sizeof(int), 0);

    

    printf("Información de SWAP enviada\n");

    while(1){   
    int32_t operacion;

    int r = recv(fd_conexion, &operacion, sizeof(int32_t), MSG_WAITALL);

    if(r <= 0){
        printf("Kernel Memory desconectado\n");
        break;
    }

    switch(operacion)
    {
        case OP_ESCRIBIR_SWAP:
        {
            uint32_t numero_bloque;

            recv(fd_conexion, &numero_bloque, sizeof(uint32_t), MSG_WAITALL);

            void* buffer = malloc(block_size_global);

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

            leer_bloque(numero_bloque, buffer);

            send(fd_conexion, buffer, block_size_global, 0);

            free(buffer);

            break;
        }

        case OP_SUSPENDER_PROCESO:
        {
            suspender_proceso(fd_conexion);
            break;
        }

        case OP_DESUSPENDER_PROCESO:
        {
            desuspender_proceso(fd_conexion);
            break;
        }       

        default:
            printf("Operacion desconocida: %d\n", operacion);
            break;
    }
}

    config_destroy(config);
    fclose(archivo_swap);

    return 0;
}

void inicializar_swap(char* path, int size)
{
    archivo_swap = fopen(path, "w+b");

    if(archivo_swap == NULL){
        perror("Error creando archivo swap");
        exit(EXIT_FAILURE);
    }

    fseek(archivo_swap, size - 1, SEEK_SET);
    fputc('\0', archivo_swap);
    fflush(archivo_swap);

    printf("Archivo SWAP creado: %s\n", path);
    printf("Tamaño: %d bytes\n", size);
}

void escribir_bloque(uint32_t numero_bloque, void* buffer)
{
    long offset = numero_bloque * block_size_global;

    fseek(archivo_swap, offset, SEEK_SET);

    size_t escritos = fwrite(buffer, 1, block_size_global, archivo_swap);

    fflush(archivo_swap);

    if(escritos != block_size_global){
        printf("Error escribiendo bloque %u\n", numero_bloque);
        return;
    }

    printf("## Escritura del bloque: %u\n", numero_bloque);
}

void leer_bloque(uint32_t numero_bloque, void* buffer)
{
    long offset = numero_bloque * block_size_global;

    fseek(archivo_swap, offset, SEEK_SET);

    size_t leidos = fread(buffer, 1, block_size_global, archivo_swap);

    if(leidos != block_size_global){
        printf("Error leyendo bloque %u\n", numero_bloque);
        return;
    }

    printf("## Lectura del bloque: %u\n", numero_bloque);
}

void suspender_proceso(int fd_conexion)
{
    uint32_t cantidad_bloques;

    recv(
        fd_conexion,
        &cantidad_bloques,
        sizeof(uint32_t),
        MSG_WAITALL
    );

    printf(
        "Suspendiendo proceso. Cantidad de bloques: %u\n",
        cantidad_bloques
    );

    for(uint32_t i = 0; i < cantidad_bloques; i++)
    {
        uint32_t numero_bloque;

        recv(
            fd_conexion,
            &numero_bloque,
            sizeof(uint32_t),
            MSG_WAITALL
        );

        void* buffer = malloc(block_size_global);

        recv(
            fd_conexion,
            buffer,
            block_size_global,
            MSG_WAITALL
        );

        escribir_bloque(numero_bloque, buffer);

        free(buffer);
    }

    int32_t resultado = 1;

    send(
        fd_conexion,
        &resultado,
        sizeof(int32_t),
        0
    );

    printf("Proceso suspendido correctamente\n");
}

void desuspender_proceso(int fd_conexion)
{
    uint32_t cantidad_bloques;

    recv(
        fd_conexion,
        &cantidad_bloques,
        sizeof(uint32_t),
        MSG_WAITALL
    );

    printf(
        "Desuspendiendo proceso. Cantidad de bloques: %u\n",
        cantidad_bloques
    );

    for(uint32_t i = 0; i < cantidad_bloques; i++)
    {
        uint32_t numero_bloque;

        recv(
            fd_conexion,
            &numero_bloque,
            sizeof(uint32_t),
            MSG_WAITALL
        );

        void* buffer = malloc(block_size_global);

        leer_bloque(numero_bloque, buffer);

        send(
            fd_conexion,
            buffer,
            block_size_global,
            0
        );

        free(buffer);
    }

    printf("Proceso desuspendido correctamente\n");
}