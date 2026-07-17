#include <utils/hello.h>
#include <utils/connect.h>

#include <stdio.h>
#include <stdlib.h>
#include <stdint.h>
#include <string.h>
#include <unistd.h>
#include <pthread.h>
#include <sys/socket.h>

#define PUERTO_KERNEL_MEMORY "4444"

typedef struct {
    void* memoria;
    uint32_t tamanio;
    pthread_mutex_t mutex;
} t_memory_stick;

typedef struct {
    int fd;
    t_memory_stick* stick;
} t_cliente_stick;

int rango_valido(t_memory_stick* stick, uint32_t direccion, uint32_t tamanio) {
    if (tamanio == 0) return 0;
    if (direccion >= stick->tamanio) return 0;
    if (direccion + tamanio > stick->tamanio) return 0;
    if (direccion + tamanio < direccion) return 0;

    return 1;
}

void enviar_estado(int fd, int32_t estado) {
    send(fd, &estado, sizeof(int32_t), 0);
}

void atender_lectura(int fd, t_memory_stick* stick) {
    uint32_t direccion;
    uint32_t tamanio;

    if (recv(fd, &direccion, sizeof(uint32_t), MSG_WAITALL) <= 0) return;
    if (recv(fd, &tamanio, sizeof(uint32_t), MSG_WAITALL) <= 0) return;

    if (!rango_valido(stick, direccion, tamanio)) {
        enviar_estado(fd, -1);
        return;
    }

    void* buffer = malloc(tamanio);
    if (buffer == NULL) {
        enviar_estado(fd, -1);
        return;
    }

    pthread_mutex_lock(&stick->mutex);
    memcpy(buffer, (char*) stick->memoria + direccion, tamanio);
    pthread_mutex_unlock(&stick->mutex);

    enviar_estado(fd, 0);
    send(fd, buffer, tamanio, 0);

    printf("## Lectura de %u bytes\n", tamanio);

    free(buffer);
}

void atender_escritura(int fd, t_memory_stick* stick) {
    uint32_t direccion;
    uint32_t tamanio;

    if (recv(fd, &direccion, sizeof(uint32_t), MSG_WAITALL) <= 0) return;
    if (recv(fd, &tamanio, sizeof(uint32_t), MSG_WAITALL) <= 0) return;

    if (!rango_valido(stick, direccion, tamanio)) {
        enviar_estado(fd, -1);
        return;
    }

    void* buffer = malloc(tamanio);
    if (buffer == NULL) {
        enviar_estado(fd, -1);
        return;
    }

    if (recv(fd, buffer, tamanio, MSG_WAITALL) <= 0) {
        free(buffer);
        return;
    }

    pthread_mutex_lock(&stick->mutex);
    memcpy((char*) stick->memoria + direccion, buffer, tamanio);
    pthread_mutex_unlock(&stick->mutex);

    enviar_estado(fd, 0);

    printf("## Escritura de %u bytes\n", tamanio);

    free(buffer);
}

void* atender_cliente_memory_stick(void* arg) {
    t_cliente_stick* cliente = (t_cliente_stick*) arg;

    int fd = cliente->fd;
    t_memory_stick* stick = cliente->stick;

    free(cliente);

    int32_t tipo_modulo;

    if (recv(fd, &tipo_modulo, sizeof(int32_t), MSG_WAITALL) <= 0) {
        close(fd);
        return NULL;
    }

    int32_t ok = 0;
    send(fd, &ok, sizeof(int32_t), 0);

    if (tipo_modulo == MODULO_CPU) {
        uint32_t id_cpu;

        if (recv(fd, &id_cpu, sizeof(uint32_t), MSG_WAITALL) <= 0) {
            close(fd);
            return NULL;
        }

        printf("## CPU %u Conectada\n", id_cpu);
    }

    while (1) {
        int32_t operacion;

        int recibidos = recv(fd, &operacion, sizeof(int32_t), MSG_WAITALL);

        if (recibidos <= 0) {
            break;
        }

        switch (operacion) {
            case OP_LEER_MEMORIA:
                atender_lectura(fd, stick);
                break;

            case OP_ESCRIBIR_MEMORIA:
                atender_escritura(fd, stick);
                break;

            default:
                enviar_estado(fd, -1);
                break;
        }
    }

    close(fd);
    return NULL;
}

void* atender_kernel_memory(void* arg)
{
    t_cliente_stick* cliente =
        (t_cliente_stick*) arg;

    int fd = cliente->fd;
    t_memory_stick* stick = cliente->stick;

    free(cliente);

    while(1)
    {
        int32_t operacion;

        int recibidos = recv(
            fd,
            &operacion,
            sizeof(int32_t),
            MSG_WAITALL
        );

        if(recibidos <= 0)
        {
            break;
        }

        switch(operacion)
        {
            case OP_LEER_MEMORIA:
                atender_lectura(fd, stick);
                break;

            case OP_ESCRIBIR_MEMORIA:
                atender_escritura(fd, stick);
                break;

            default:
                enviar_estado(fd, -1);
                break;
        }
    }

    close(fd);

    return NULL;
}

int main(int argc, char* argv[]) {
    saludar("memory_stick");

    if (argc < 3) {
        printf("Uso: %s <tamanio_memoria>\n", argv[0]);
        return EXIT_FAILURE;
    }

    t_memory_stick stick;

    stick.tamanio = atoi(argv[1]);

    if (stick.tamanio == 0) {
        printf("El tamanio de memoria debe ser mayor a 0\n");
        return EXIT_FAILURE;
    }

    stick.memoria = malloc(stick.tamanio);
    pthread_mutex_init(&stick.mutex, NULL);

    if (stick.memoria == NULL) {
        printf("No se pudo reservar memoria\n");
        return EXIT_FAILURE;
    }

    memset(stick.memoria, 0, stick.tamanio);

    int fd_kernel_memory = creaConex("127.0.0.1", PUERTO_KERNEL_MEMORY);

    if (fd_kernel_memory == -1) {
        printf("No se pudo conectar a Kernel Memory\n");
        free(stick.memoria);
        return EXIT_FAILURE;
    }

    handC(fd_kernel_memory, MODULO_MEMORIASTICK);


    send(fd_kernel_memory, &stick.tamanio, sizeof(uint32_t), 0);

    printf("Memory Stick: tamaño enviado = %u\n", stick.tamanio);

    printf("## Conectado a Kernel Memory\n");

/*
 * Kernel Memory también necesita enviar operaciones de
 * lectura y escritura por la conexión que inició el Memory Stick.
 */

t_cliente_stick* cliente_kernel =
    malloc(sizeof(t_cliente_stick));

if(cliente_kernel == NULL)
{
    printf(
        "No se pudo crear la estructura para Kernel Memory\n"
    );

    close(fd_kernel_memory);
    free(stick.memoria);

    return EXIT_FAILURE;
}

cliente_kernel->fd = fd_kernel_memory;
cliente_kernel->stick = &stick;

pthread_t hilo_kernel_memory;

if(
    pthread_create(
        &hilo_kernel_memory,
        NULL,
        atender_kernel_memory,
        cliente_kernel
    ) != 0
)
{
    perror("pthread_create");

    close(fd_kernel_memory);
    free(cliente_kernel);
    free(stick.memoria);

    return EXIT_FAILURE;
}

pthread_detach(hilo_kernel_memory);

int fd_escucha = inicServ(argv[2]);

    if (fd_escucha == -1) {
        free(stick.memoria);
        close(fd_kernel_memory);
        return EXIT_FAILURE;
    }

    while (1) {
        int fd_cliente = accept(fd_escucha, NULL, NULL);

        if (fd_cliente == -1) {
            perror("accept");
            continue;
        }

        t_cliente_stick* cliente = malloc(sizeof(t_cliente_stick));

        if (cliente == NULL) {
            close(fd_cliente);
            continue;
        }

        cliente->fd = fd_cliente;
        cliente->stick = &stick;

        pthread_t hilo;

        if (pthread_create(&hilo, NULL, atender_cliente_memory_stick, cliente) != 0) {
            perror("pthread_create");
            close(fd_cliente);
            free(cliente);
            continue;
        }

        pthread_detach(hilo);
    }

    close(fd_kernel_memory);
    free(stick.memoria);
    pthread_mutex_destroy(&stick.mutex);

    return EXIT_SUCCESS;
}