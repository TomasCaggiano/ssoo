#include <utils/hello.h>
#include <utils/connect.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdint.h>
#include <unistd.h>
#include <pthread.h>
#include <stdbool.h>
#include <commons/collections/list.h>

#define MAX_LINE 128

// CheckPoint 3
typedef struct
{
    uint32_t id;
    uint32_t base;
    uint32_t limite;
} t_segmento;

typedef struct
{
    uint32_t base;
    uint32_t tamanio;
} t_hueco;

typedef struct
{
    uint32_t pid;

    // Registros de la CPU
    uint32_t PC;
    uint8_t AX, BX, CX, DX;
    uint32_t EAX, EBX, ECX, EDX;
    uint32_t SI, DI;

    char *path;

    // Tabla de segmentos
    t_list *segmentos;

} t_contexto;

// =========== VARIABLES GLOBALES ================
t_list *contextos;
pthread_mutex_t mutex_contextos;

t_list *huecos_libres;
pthread_mutex_t mutex_huecos;

char *algoritmo_asignacion = "BEST"; // o "WORST"

int fd_memory_stick = -1;
pthread_mutex_t mutex_memory_stick;

// TODO: leer SEGMENT_MAX_SIZE del archivo de configuración (memory.config)
// Por ahora hardcodeado en 256 hasta implementar lectura de config
// Usar config_get_int_value(config, "SEGMENT_MAX_SIZE")
uint32_t tam_max_segmento = 256;

//================================================

/*
Dado el path de un archivo de instrucciones y un numero de linea (PC),
lee el archivo linea por linea hasta llegar a la linea que corresponde
al PC (Program Counter) y la guarda en el buffer. Si el PC esta fuera de rango devuelve "EXIT"
*/

int obtener_instruccion(const char *path, uint32_t pc, char *buffer)
{
    FILE *archivo = fopen(path, "r");
    if (archivo == NULL)
    {
        printf("Error abriendo archivo: %s\n", path);
        return -1;
    }

    char linea[MAX_LINE];
    uint32_t linea_actual = 0;

    while (fgets(linea, MAX_LINE, archivo))
    {
        linea[strcspn(linea, "\n")] = '\0'; // strcspn es una función de C que busca la primera
        // ocurrencia de un caracter dentro de un string y te devuelve la posición donde lo encontró
        if (linea_actual == pc)
        {
            strncpy(buffer, linea, MAX_LINE);
            fclose(archivo);
            return 0;
        }
        linea_actual++;
    }

    fclose(archivo);
    // Si el PC está fuera de rango devolvemos EXIT
    strncpy(buffer, "EXIT", MAX_LINE);
    return 0;
}

/* Crea un nuevo contexto de ejecucion para un proceso.
   Inicializa todos los registros en 0 (el proceso aun no ejecuto nada)
   y crea una tabla de segmentos vacia (aun no tiene memoria asignada).
   Devuelve un puntero al contexto creado. */

t_contexto *contexto_crear(uint32_t pid, char *path)
{
    t_contexto *ctx = malloc(sizeof(t_contexto));

    ctx->pid = pid;
    ctx->path = strdup(path);

    // Registros todos en 0
    ctx->PC = 0;
    ctx->AX = 0;
    ctx->BX = 0;
    ctx->CX = 0;
    ctx->DX = 0;
    ctx->EAX = 0;
    ctx->EBX = 0;
    ctx->ECX = 0;
    ctx->EDX = 0;
    ctx->SI = 0;
    ctx->DI = 0;

    // Tabla de segmentos vacía
    ctx->segmentos = list_create();

    return ctx;
}

/* Busca y devuelve el contexto de ejecucion de un proceso dado su PID.
   Usa una variable global auxiliar (ctx_pid_buscado) porque list_find
   solo acepta funciones de comparacion con un unico parametro.
   Devuelve NULL si no encuentra el contexto. */

static uint32_t ctx_pid_buscado;

bool mismo_pid_contexto(void *elemento)
{
    t_contexto *ctx = (t_contexto *)elemento;
    return ctx->pid == ctx_pid_buscado;
}

t_contexto *contexto_buscar(uint32_t pid)
{
    ctx_pid_buscado = pid;
    return list_find(contextos, mismo_pid_contexto);
}

t_hueco *best_fit(uint32_t tamanio)
{
    t_hueco *mejor = NULL;
    for (int i = 0; i < list_size(huecos_libres); i++)
    {
        t_hueco *hueco = list_get(huecos_libres, i);
        if (hueco->tamanio >= tamanio && (mejor == NULL || hueco->tamanio < mejor->tamanio))
        {
            mejor = hueco;
        }
    }
    return mejor;
}

t_hueco *worst_fit(uint32_t tamanio)
{
    t_hueco *mejor = NULL;
    for (int i = 0; i < list_size(huecos_libres); i++)
    {
        t_hueco *hueco = list_get(huecos_libres, i);
        if (hueco->tamanio >= tamanio && (mejor == NULL || hueco->tamanio > mejor->tamanio))
        {
            mejor = hueco;
        }
    }
    return mejor;
}

t_hueco *seleccionar_hueco(uint32_t tamanio)
{
    if (strcmp(algoritmo_asignacion, "BEST") == 0)
    {
        return best_fit(tamanio);
    }
    else
    {
        return worst_fit(tamanio);
    }
}
// ======================================
// COMPACTACION Y LIBERACION DE SEGMENTOS
// ======================================

void consolidar_huecos()
{
    for (int i = 0; i < list_size(huecos_libres); i++)
    {
        t_hueco* h1 = list_get(huecos_libres, i);

        for (int j = i + 1; j < list_size(huecos_libres); j++)
        {
            t_hueco* h2 = list_get(huecos_libres, j);

            if (h1->base + h1->tamanio == h2->base)
            {
                h1->tamanio += h2->tamanio;

                list_remove(huecos_libres, j);
                free(h2);

                j--;
            }
        }
    }
}

uint32_t espacio_total_libre()
{
    uint32_t total = 0;

    for(int i = 0; i < list_size(huecos_libres); i++)
    {
        t_hueco* h = list_get(huecos_libres, i);
        total += h->tamanio;
    }

    return total;
}

void compactar_memoria()
{
    uint32_t proxima_base = 0;

    pthread_mutex_lock(&mutex_contextos);

    for(int i = 0; i < list_size(contextos); i++)
    {
        t_contexto* ctx = list_get(contextos, i);

        for(int j = 0; j < list_size(ctx->segmentos); j++)
        {
            t_segmento* seg = list_get(ctx->segmentos, j);

            seg->base = proxima_base;
            proxima_base += seg->limite;
        }
    }

    pthread_mutex_unlock(&mutex_contextos);

    list_clean_and_destroy_elements(huecos_libres, free);

    t_hueco* nuevo = malloc(sizeof(t_hueco));

    nuevo->base = proxima_base;
    nuevo->tamanio = espacio_total_libre();

    list_add(huecos_libres, nuevo);

    printf("## Compactacion realizada\n");
}
// El Kernel Memory tiene que recibir el PID y el PC, y mandar la instrucción.

/* Esta funcion se ejecuta en un hilo separado por cada cliente que se conecta.
Puede atender tanto a la CPU como al Scheduler.
Primero hace el handshake para saber que modulo se conecto,
y despues entra en un loop recibiendo mensajes y respondiendo segun el tipo.*/

int memory_stick_conectado(void)
{
    return fd_memory_stick != -1;
}

void enviar_error(int fd)
{
    int32_t error = -1;
    send(fd, &error, sizeof(int32_t), 0);
}

void reenviar_lectura_a_memory_stick(int fd_cliente)
{
    uint32_t pid, direccion, tamanio;
    recv(fd_cliente, &pid, sizeof(uint32_t), MSG_WAITALL);
    recv(fd_cliente, &direccion, sizeof(uint32_t), MSG_WAITALL);
    recv(fd_cliente, &tamanio, sizeof(uint32_t), MSG_WAITALL);

    if (!memory_stick_conectado())
    {
        enviar_error(fd_cliente);
        return;
    }

    int32_t operacion = OP_LEER_MEMORIA;
    int32_t estado;

    pthread_mutex_lock(&mutex_memory_stick);
    send(fd_memory_stick, &operacion, sizeof(int32_t), 0);
    send(fd_memory_stick, &direccion, sizeof(uint32_t), 0);
    send(fd_memory_stick, &tamanio, sizeof(uint32_t), 0);
    recv(fd_memory_stick, &estado, sizeof(int32_t), MSG_WAITALL);
    send(fd_cliente, &estado, sizeof(int32_t), 0);

    if (estado == 0)
    {
        void *buffer = malloc(tamanio);
        recv(fd_memory_stick, buffer, tamanio, MSG_WAITALL);
        send(fd_cliente, buffer, tamanio, 0);
        free(buffer);
    }
    pthread_mutex_unlock(&mutex_memory_stick);

    printf("## PID: %u - Lectura - Dir. Fisica: %u - Tamaño: %u\n", pid, direccion, tamanio);
}

void reenviar_escritura_a_memory_stick(int fd_cliente)
{
    uint32_t pid, direccion, tamanio;
    recv(fd_cliente, &pid, sizeof(uint32_t), MSG_WAITALL);
    recv(fd_cliente, &direccion, sizeof(uint32_t), MSG_WAITALL);
    recv(fd_cliente, &tamanio, sizeof(uint32_t), MSG_WAITALL);

    void *buffer = malloc(tamanio);
    recv(fd_cliente, buffer, tamanio, MSG_WAITALL);

    if (!memory_stick_conectado())
    {
        free(buffer);
        enviar_error(fd_cliente);
        return;
    }

    int32_t operacion = OP_ESCRIBIR_MEMORIA;
    int32_t estado;

    pthread_mutex_lock(&mutex_memory_stick);
    send(fd_memory_stick, &operacion, sizeof(int32_t), 0);
    send(fd_memory_stick, &direccion, sizeof(uint32_t), 0);
    send(fd_memory_stick, &tamanio, sizeof(uint32_t), 0);
    send(fd_memory_stick, buffer, tamanio, 0);
    recv(fd_memory_stick, &estado, sizeof(int32_t), MSG_WAITALL);
    pthread_mutex_unlock(&mutex_memory_stick);

    send(fd_cliente, &estado, sizeof(int32_t), 0);
    printf("## PID: %u - Escritura - Dir. Fisica: %u - Tamaño: %u\n", pid, direccion, tamanio);
    free(buffer);
}

void enviar_contexto(int fd, t_contexto* ctx)
{
    // =========================
    // Registros
    // =========================
    send(fd, &ctx->PC,  sizeof(uint32_t), 0);

    send(fd, &ctx->AX,  sizeof(uint8_t), 0);
    send(fd, &ctx->BX,  sizeof(uint8_t), 0);
    send(fd, &ctx->CX,  sizeof(uint8_t), 0);
    send(fd, &ctx->DX,  sizeof(uint8_t), 0);

    send(fd, &ctx->EAX, sizeof(uint32_t), 0);
    send(fd, &ctx->EBX, sizeof(uint32_t), 0);
    send(fd, &ctx->ECX, sizeof(uint32_t), 0);
    send(fd, &ctx->EDX, sizeof(uint32_t), 0);

    send(fd, &ctx->SI,  sizeof(uint32_t), 0);
    send(fd, &ctx->DI,  sizeof(uint32_t), 0);

    // =========================
    // Tabla de segmentos
    // =========================
    uint32_t cantidad = list_size(ctx->segmentos);

    send(fd, &cantidad, sizeof(uint32_t), 0);

    for (uint32_t i = 0; i < cantidad; i++)
    {
        t_segmento* seg = list_get(ctx->segmentos, i);

        send(fd, &seg->id,     sizeof(uint32_t), 0);
        send(fd, &seg->base,   sizeof(uint32_t), 0);
        send(fd, &seg->limite, sizeof(uint32_t), 0);
    }

    // IMPORTANTE:
    // enviar al  final porque así lo espera la CPU
    send(fd, &tam_max_segmento, sizeof(uint32_t), 0);
}

void recibir_contexto(int fd, t_contexto* ctx) {
    // Registros
    recv(fd, &ctx->PC,  sizeof(uint32_t), MSG_WAITALL);
    recv(fd, &ctx->AX,  sizeof(uint8_t),  MSG_WAITALL);
    recv(fd, &ctx->BX,  sizeof(uint8_t),  MSG_WAITALL);
    recv(fd, &ctx->CX,  sizeof(uint8_t),  MSG_WAITALL);
    recv(fd, &ctx->DX,  sizeof(uint8_t),  MSG_WAITALL);
    recv(fd, &ctx->EAX, sizeof(uint32_t), MSG_WAITALL);
    recv(fd, &ctx->EBX, sizeof(uint32_t), MSG_WAITALL);
    recv(fd, &ctx->ECX, sizeof(uint32_t), MSG_WAITALL);
    recv(fd, &ctx->EDX, sizeof(uint32_t), MSG_WAITALL);
    recv(fd, &ctx->SI,  sizeof(uint32_t), MSG_WAITALL);
    recv(fd, &ctx->DI,  sizeof(uint32_t), MSG_WAITALL);

    // Tabla de segmentos
    uint32_t cantidad;
    recv(fd, &cantidad, sizeof(uint32_t), MSG_WAITALL);

    // Limpiamos la lista vieja
    list_clean_and_destroy_elements(ctx->segmentos, free);

    for (int i = 0; i < cantidad; i++) {
        t_segmento* seg = malloc(sizeof(t_segmento));
        recv(fd, &seg->id,     sizeof(uint32_t), MSG_WAITALL);
        recv(fd, &seg->base,   sizeof(uint32_t), MSG_WAITALL);
        recv(fd, &seg->limite, sizeof(uint32_t), MSG_WAITALL);
        list_add(ctx->segmentos, seg);
    }
}

void *atender_cliente_memory(void *arg)
{

    /* Recuperamos el file descriptor del cliente.
    Lo casteamos de void* a int* y lo desreferenciamos para obtener el valor.
    Liberamos la memoria porque fue reservada con malloc en el loop principal. */

    int fd = *(int *)arg;
    free(arg);

    // Handshake: recibimos que modulo se conecto
    // y le respondemos OK para confirmar la conexion.
    int32_t tipo_modulo;
    recv(fd, &tipo_modulo, sizeof(int32_t), MSG_WAITALL);

    if (tipo_modulo == MODULO_CPU) {
    printf("## CPU Conectada - FD: %d\n", fd);
    } else if (tipo_modulo == MODULO_KERNELSCHEDULER) {
    printf("## Kernel Scheduler Conectado - FD del socket: %d\n", fd);
    } else if (tipo_modulo == MODULO_MEMORIASTICK) {
    pthread_mutex_lock(&mutex_memory_stick);
    fd_memory_stick = fd;
    pthread_mutex_unlock(&mutex_memory_stick);
    }

    // Respondemos OK para confirmar la conexion
    int32_t resultado_ok = 0;
    send(fd, &resultado_ok, sizeof(int32_t), 0);

    // Despues del OK, leemos el tamaño del Memory Stick
    if (tipo_modulo == MODULO_MEMORIASTICK) {
    uint32_t tamanio_stick;
    recv(fd, &tamanio_stick, sizeof(uint32_t), MSG_WAITALL);

    t_hueco* hueco = malloc(sizeof(t_hueco));
    hueco->base = 0;
    hueco->tamanio = tamanio_stick;

    pthread_mutex_lock(&mutex_huecos);
    list_add(huecos_libres, hueco);
    pthread_mutex_unlock(&mutex_huecos);

    printf("## Memory Stick de %u bytes Conectado - FD: %d\n", tamanio_stick, fd);
}

    // Respondemos OK para confirmar la conexion
    int32_t ok = 0;
    send(fd, &ok, sizeof(int32_t), 0);

    // Loop principal: nos quedamos esperando mensajes del cliente.
    // Cada mensaje empieza con un codigo de operacion que nos dice que tipo es.
    while (1)
    {

        // Recibimos el codigo de operacion.
        // Si recv devuelve 0 o negativo el cliente se desconecto, salimos.
        int32_t operacion;
        int r = recv(fd, &operacion, sizeof(int32_t), MSG_WAITALL);
        if (r <= 0)
            break;

        switch (operacion)
        {

            /* La CPU pide una instruccion.
            Recibe PID y PC, busca la instruccion en el archivo
            y se la devuelve a la CPU.*/

        case OP_FETCH:
        {
            uint32_t pid, pc;
            recv(fd, &pid, sizeof(uint32_t), MSG_WAITALL);
            recv(fd, &pc, sizeof(uint32_t), MSG_WAITALL);

            char respuesta[MAX_LINE];
            memset(respuesta, 0, MAX_LINE);

            t_contexto *ctx = contexto_buscar(pid);

            if (ctx == NULL)
            {
                strncpy(respuesta, "EXIT", MAX_LINE);
            }
            else
            {
                obtener_instruccion(ctx->path, pc, respuesta);
            }

            printf("## PID: %u - Obtener instrucción: %u - Instrucción: %s\n", pid, pc, respuesta);
            send(fd, respuesta, MAX_LINE, 0);
            break;
        }

        /* El Scheduler pregunta cuanto espacio libre hay.
        Por ahora devolvemos un valor fijo (mock).
        Cuando implementemos la memoria real esto cambia.*/
        case OP_ESPACIO_LIBRE:
        {
            uint32_t espacio_libre = 0;

            // Sumamos el tamanio de todos los huecos libres
            for (int i = 0; i < list_size(huecos_libres); i++)
            {
                t_hueco *hueco = list_get(huecos_libres, i);
                espacio_libre += hueco->tamanio;
            }

            send(fd, &espacio_libre, sizeof(uint32_t), 0);
            printf("## Espacio libre solicitado - Respondiendo: %u bytes\n", espacio_libre);
            break;
        }

        // El Scheduler avisa que creo un proceso nuevo.
        // Recibimos el PID y el path del archivo y los agregamos a la tabla.
        case OP_CREAR_PROCESO:
        {
            uint32_t pid;
            recv(fd, &pid, sizeof(uint32_t), MSG_WAITALL);

            char path[256];
            recv(fd, path, 256, MSG_WAITALL);

            // ctx es simplemente una variable que guarda la dirección de memoria del contexto que
            // cree con malloc dentro de contexto_crear.
            t_contexto *ctx = contexto_crear(pid, path);

            pthread_mutex_lock(&mutex_contextos);
            list_add(contextos, ctx);
            pthread_mutex_unlock(&mutex_contextos);

            printf("## PID: %u - Proceso Creado\n", pid);
            break;
        }

        // La CPU quiere leer datos de memoria.
        // Por ahora solo respondemos OK sin implementar la lectura real.
        case OP_LEER_MEMORIA:
        {
            reenviar_lectura_a_memory_stick(fd);
            break;
        }

        // La CPU quiere escribir datos en memoria.
        // Por ahora solo respondemos OK sin implementar la escritura real.
        case OP_ESCRIBIR_MEMORIA:
        {
            reenviar_escritura_a_memory_stick(fd);
            break;
        }

        case OP_CREAR_SEGMENTO:{
            uint32_t pid;
            uint32_t id_segmento;
            uint32_t tamanio;

            recv(fd, &pid, sizeof(uint32_t), MSG_WAITALL);
            recv(fd, &id_segmento, sizeof(uint32_t), MSG_WAITALL);
            recv(fd, &tamanio, sizeof(uint32_t), MSG_WAITALL);

            t_contexto* ctx = contexto_buscar(pid);

            if(ctx == NULL){
                int32_t error = -1;
                send(fd, &error, sizeof(int32_t), 0);
                break;
            }

            t_hueco* hueco = seleccionar_hueco(tamanio);

            if(hueco == NULL){
                uint32_t libre = espacio_total_libre();

                if(libre >= tamanio){
                    compactar_memoria();

                    hueco = seleccionar_hueco(tamanio);
                }
            }

            if(hueco == NULL){
                int32_t error = -1;
                send(fd, &error, sizeof(int32_t), 0);
                break;
            }

            t_segmento* seg = malloc(sizeof(t_segmento));

            seg->id = id_segmento;
            seg->base = hueco->base;
            seg->limite = tamanio;

            list_add(ctx->segmentos, seg);

            hueco->base += tamanio;
            hueco->tamanio -= tamanio;

            if(hueco->tamanio == 0){
                list_remove_element(huecos_libres, hueco);
                free(hueco);
            }

            printf("## PID: %u - Segmento Creado %u - Tamaño: %u\n", pid, id_segmento, tamanio);

            int32_t ok = 0;

            send(fd, &ok, sizeof(int32_t), 0);

            break;
    }
        case OP_ELIMINAR_SEGMENTO:
    {
        uint32_t pid;
        uint32_t id_segmento;

        recv(fd, &pid, sizeof(uint32_t), MSG_WAITALL);
        recv(fd, &id_segmento, sizeof(uint32_t), MSG_WAITALL);

        t_contexto* ctx = contexto_buscar(pid);

        if(ctx == NULL) {
            int32_t error = -1;
            send(fd, &error, sizeof(int32_t), 0);
            break;
        }

        bool encontrado = false;

        for(int i = 0; i < list_size(ctx->segmentos); i++)
        {
            t_segmento* seg = list_get(ctx->segmentos, i);

            if(seg->id == id_segmento)
            {
                t_hueco* hueco = malloc(sizeof(t_hueco));

                hueco->base = seg->base;
                hueco->tamanio = seg->limite;

                list_add(huecos_libres, hueco);

                list_remove(ctx->segmentos, i);

                free(seg);

                consolidar_huecos();

                encontrado = true;

            printf("## PID: %u - Segmento Eliminado %u\n", pid, id_segmento);
            break;
        }
    }

    int32_t resultado = encontrado ? 0 : -1;

    send(fd, &resultado, sizeof(int32_t), 0);

    break;
}

        case OP_OBTENER_CONTEXTO: {
         uint32_t pid;
        recv(fd, &pid, sizeof(uint32_t), MSG_WAITALL);

        t_contexto* ctx = contexto_buscar(pid);

        if (ctx == NULL) {
        int32_t error = -1;
        send(fd, &error, sizeof(int32_t), 0);
        break;
        }

        int32_t ok = 0;
        send(fd, &ok, sizeof(int32_t), 0);

        enviar_contexto(fd, ctx);
        break;
        
        }

        case OP_GUARDAR_CONTEXTO: {
        uint32_t pid;
        recv(fd, &pid, sizeof(uint32_t), MSG_WAITALL);

        t_contexto* ctx = contexto_buscar(pid);

        if (ctx == NULL) {
        int32_t error = -1;
        send(fd, &error, sizeof(int32_t), 0);
        break;
        }

        recibir_contexto(fd, ctx);

        int32_t resultado_ok = 0;
        send(fd, &resultado_ok, sizeof(int32_t), 0);
        break;
        }
    }
}

    // Cuando el cliente se desconecta cerramos el socket
    close(fd);
    return NULL;
}

//---------------------------//
// -------- MAIN ----------- //
//---------------------------//

int main(int argc, char *argv[])
{
    saludar("kernel_memory");

    contextos = list_create();
    pthread_mutex_init(&mutex_contextos, NULL);

    huecos_libres = list_create();
    pthread_mutex_init(&mutex_huecos, NULL);

    pthread_mutex_init(&mutex_memory_stick, NULL);

    // Iniciamos el servidor en el puerto 4444
    int fd_escucha = inicServ("4444");
    if (fd_escucha == -1)
    {
        printf("Error iniciando servidor\n");
        return 1;
    }

    // Loop principal: acepta conexiones y crea un hilo por cada una
    while (1)
    {
        int *fd_cliente = malloc(sizeof(int));
        *fd_cliente = accept(fd_escucha, NULL, NULL);

        if (*fd_cliente == -1)
        {
            perror("accept");
            free(fd_cliente);
            continue;
        }

        pthread_t hilo;
        pthread_create(&hilo, NULL, atender_cliente_memory, fd_cliente);
        pthread_detach(hilo);
    }

    return 0;
}
