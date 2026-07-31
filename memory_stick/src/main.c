#include <utils/hello.h>
#include <utils/connect.h>
#include <commons/config.h>
#include <stdio.h>
#include <stdlib.h>
#include <stdint.h>
#include <string.h>
#include <unistd.h>
#include <pthread.h>
#include <sys/socket.h>
#include <signal.h>
#include <commons/log.h>
#define PUERTO_KERNEL_MEMORY "4444"

typedef struct {
    void* memoria;
    uint32_t tamanio;
    int memory_delay;
    pthread_mutex_t mutex;
} t_memory_stick;

typedef struct {
    int fd;
    t_memory_stick* stick;
    t_log* logger;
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

void atender_lectura(int fd, t_memory_stick* stick, t_log* logger) {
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
    usleep(stick->memory_delay * 1000);
    enviar_estado(fd, 0);
    send(fd, buffer, tamanio, 0);

    log_info(logger, "## Lectura de %u bytes", tamanio);

    free(buffer);
}

void atender_escritura(int fd, t_memory_stick* stick, t_log* logger) {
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
    usleep(stick->memory_delay * 1000);
    enviar_estado(fd, 0);

    log_info(logger, "## Escritura de %u bytes", tamanio);

    free(buffer);
}

void atender_operaciones_stick(int fd, t_memory_stick* stick, t_log* logger) {
    while (1) {
        int32_t operacion;

        int recibidos = recv(fd, &operacion, sizeof(int32_t), MSG_WAITALL);

        if (recibidos <= 0) {
            break;
        }

        switch (operacion) {
            case OP_LEER_MEMORIA:
                atender_lectura(fd, stick, logger);
                break;

            case OP_ESCRIBIR_MEMORIA:
                atender_escritura(fd, stick, logger);
                break;

            default:
                enviar_estado(fd, -1);
                break;
        }
    }
}

void* atender_cliente_memory_stick(void* arg) {
    t_cliente_stick* cliente = (t_cliente_stick*) arg;
    t_log* logger = cliente->logger;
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

        log_info(logger, "## CPU %u Conectada", id_cpu);
    }

    atender_operaciones_stick(fd, stick, logger);

    close(fd);
    return NULL;
}

// Hilo dedicado exclusivamente al socket contra Kernel Memory (el que se
// abrió al arrancar, MODULO_MEMORIASTICK). Kernel Memory reutiliza ese
// mismo fd para mandar OP_LEER_MEMORIA/OP_ESCRIBIR_MEMORIA en cualquier
// momento (compactacion, STDIN, STDOUT), asi que alguien tiene que
// quedarse escuchandolo para siempre, igual que con cada conexion de CPU.
void* atender_kernel_memory(void* arg) {
    t_cliente_stick* cliente = (t_cliente_stick*) arg;
    t_log* logger = cliente->logger;
    int fd = cliente->fd;
    t_memory_stick* stick = cliente->stick;

    free(cliente);

    atender_operaciones_stick(fd, stick, logger);

    log_info(logger, "Se perdio la conexion con Kernel Memory");
    return NULL;
}

int main(int argc, char* argv[]) {
    signal(SIGPIPE, SIG_IGN);
    saludar("memory_stick");

    if (argc < 3) {
        printf("Uso: %s <Archivo Config> <Tamaño>\n", argv[0]);
        return EXIT_FAILURE;
    }

    char* archivo_config = argv[1];

    t_memory_stick stick;
    t_config* config = config_create(archivo_config);

    if (config == NULL) {
        printf("No se pudo abrir el archivo de configuración: %s\n", archivo_config);
        return EXIT_FAILURE;
    }

    char* log_level = config_get_string_value(config, "LOG_LEVEL");
    int memory_delay = config_get_int_value(config, "MEMORY_DELAY");
    t_log* logger = log_create("memory_stick.log", "MEMORY_STICK", true, log_level_from_string(log_level));

    if (logger == NULL) {
        printf("No se pudo crear el logger\n");
        config_destroy(config);
        return EXIT_FAILURE;
    }
    
log_info(logger, "LOG_LEVEL: %s", log_level);
log_info(logger, "MEMORY_DELAY: %d", memory_delay);

stick.memory_delay = memory_delay; 
config_destroy(config);

stick.tamanio = atoi(argv[2]);

    if (stick.tamanio == 0) {
        log_error(logger, "El tamaño de memoria debe ser mayor a 0");
        return EXIT_FAILURE;
    }

    stick.memoria = malloc(stick.tamanio);

if (stick.memoria == NULL) {
    log_error(logger, "No se pudo reservar memoria");
    return EXIT_FAILURE;
}

pthread_mutex_init(&stick.mutex, NULL);

    memset(stick.memoria, 0, stick.tamanio);

    int fd_kernel_memory = creaConex(IP_MEMORY, PUERTO_KERNEL_MEMORY);

    if (fd_kernel_memory == -1) {
        log_error(logger, "No se pudo conectar a Kernel Memory");
        free(stick.memoria);
        return EXIT_FAILURE;
    }

    handC(fd_kernel_memory, MODULO_MEMORIASTICK);


    send(fd_kernel_memory, &stick.tamanio, sizeof(uint32_t), 0);

    log_info(logger, "Memory Stick: tamaño enviado = %u", stick.tamanio);

    log_info(logger, "## Conectado a Kernel Memory");

    uint32_t puerto_asignado;

if (recv(fd_kernel_memory, &puerto_asignado, sizeof(uint32_t), MSG_WAITALL) <= 0) {
    log_error(logger, "No se recibió puerto asignado por Kernel Memory");
    free(stick.memoria);
    close(fd_kernel_memory);
    return EXIT_FAILURE;
}

log_info(logger, "Memory Stick: puerto asignado = %u", puerto_asignado);

// Arrancamos a escuchar LO ANTES POSIBLE, antes de cualquier otra
// operacion (malloc, pthread_create, etc.) que pueda demorar el
// bind/listen y ampliar la ventana de carrera con la CPU, que puede
// llegar a pedirle a Kernel Memory la lista de sticks disponibles
// (y por lo tanto intentar conectarse a este puerto) apenas Kernel
// Memory nos asigno el puerto, incluso antes de que este mensaje nos
// termine de llegar por la red.
char puerto_str[16];
sprintf(puerto_str, "%u", puerto_asignado);

int fd_escucha = inicServ(puerto_str);

if (fd_escucha == -1) {
    log_error(logger, "No se pudo escuchar en el puerto asignado %u", puerto_asignado);
    free(stick.memoria);
    close(fd_kernel_memory);
    return EXIT_FAILURE;
}

log_info(logger, "## Conectado a Kernel Memory - Escuchando en puerto %u", puerto_asignado);

// Recien ahora, con el socket YA escuchando, lanzamos el hilo que
// atiende los pedidos que Kernel Memory nos mande por el canal
// existente (compactacion, reenvio de STDIN/STDOUT, etc.).
t_cliente_stick* cliente_km = malloc(sizeof(t_cliente_stick));
cliente_km->fd = fd_kernel_memory;
cliente_km->stick = &stick;
cliente_km->logger = logger;

pthread_t hilo_km;
pthread_create(&hilo_km, NULL, atender_kernel_memory, cliente_km);
pthread_detach(hilo_km);
    while (1) {
        int fd_cliente = accept(fd_escucha, NULL, NULL);

        if (fd_cliente == -1) {
            log_error(logger, "Error en accept");
            continue;
        }

        t_cliente_stick* cliente = malloc(sizeof(t_cliente_stick));

        if (cliente == NULL) {
            close(fd_cliente);
            continue;
        }

        cliente->fd = fd_cliente;
        cliente->stick = &stick;
        cliente->logger = logger;
        pthread_t hilo;

        if (pthread_create(&hilo, NULL, atender_cliente_memory_stick, cliente) != 0) {
            log_error(logger, "Error creando hilo");
            close(fd_cliente);
            free(cliente);
            continue;
        }

        pthread_detach(hilo);
    }

    close(fd_kernel_memory);
    free(stick.memoria);
    pthread_mutex_destroy(&stick.mutex);
    log_destroy(logger);
    return EXIT_SUCCESS;
}
