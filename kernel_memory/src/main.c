#include <utils/hello.h>
#include <utils/connect.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdint.h>
#include <unistd.h>
#include <pthread.h>
#include <stdbool.h>
#include <sys/socket.h>
#include <commons/collections/list.h>

#define MAX_LINE 128

<<<<<<< HEAD

// CheckPoint 3 
typedef struct {
=======
// CheckPoint 3
typedef struct
{
>>>>>>> origin/ramaian
    uint32_t id;
    uint32_t base;
    uint32_t limite;
} t_segmento;

typedef struct {
    uint32_t pid;
    t_list *instrucciones;
} t_programa;

t_list *programas;
pthread_mutex_t mutex_programas;

typedef struct
{
    uint32_t base;
    uint32_t tamanio;
} t_hueco;

typedef struct {
    int fd;
    uint32_t base;
    uint32_t tamanio;
} t_memory_stick;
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
<<<<<<< HEAD
int fd_memory_stick = -1;
int fd_swap = -1;
pthread_mutex_t mutex_memory_stick;
int swap_block_size = 0;
int swap_total_size = 0;
void escribir_en_swap(uint32_t bloque, void* buffer);
void leer_de_swap(uint32_t bloque, void* buffer);
=======
>>>>>>> origin/ramaian

t_list *huecos_libres;
pthread_mutex_t mutex_huecos;

t_list *memory_sticks;
pthread_mutex_t mutex_memory_sticks;

char *algoritmo_asignacion = "BEST"; // O "WORST"

int fd_swap = -1;
int swap_block_size = 0;
int swap_total_size = 0;


// TODO: leer SEGMENT_MAX_SIZE del archivo de configuración (memory.config)
// Por ahora hardcodeado en 256 hasta implementar lectura de config
// Usar config_get_int_value(config, "SEGMENT_MAX_SIZE")
uint32_t tam_max_segmento = 256;

//================================================

int memory_stick_conectado(void);
void escribir_en_swap(uint32_t bloque, void* buffer);
void leer_de_swap(uint32_t bloque, void* buffer);

/*
Dado el PID de un proceso y un numero de linea (PC),
busca el programa correspondiente y devuelve una COPIA (strdup)
de la instruccion en esa linea. El llamador es responsable de
hacer free() del resultado.
Si el PID no existe o el PC esta fuera de rango, devuelve un
strdup("EXIT") (también heap, también debe liberarse), para que
el contrato de "siempre liberar lo que devuelve esta función"
sea uniforme y no haya que distinguir casos.
*/
char *obtener_instruccion(uint32_t pid, uint32_t pc)
{
    pthread_mutex_lock(&mutex_programas);

    for (int i = 0; i < list_size(programas); i++)
    {
        t_programa *p = list_get(programas, i);

        if (p->pid == pid)
        {
            if (pc >= list_size(p->instrucciones))
            {
                pthread_mutex_unlock(&mutex_programas);
                return strdup("EXIT");
            }

            char *instr = list_get(p->instrucciones, pc);
            char *copia = strdup(instr);

            pthread_mutex_unlock(&mutex_programas);
            return copia;
        }
    }

    pthread_mutex_unlock(&mutex_programas);
    return strdup("EXIT");
}

t_contexto *contexto_crear(uint32_t pid, char *path)
{
    t_contexto *ctx = malloc(sizeof(t_contexto));

    ctx->pid = pid;
    ctx->path = strdup(path);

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

    ctx->segmentos = list_create();

    return ctx;
}

void destruir_contexto(t_contexto *ctx)
{
    if (ctx == NULL)
        return;

    free(ctx->path);
    list_destroy_and_destroy_elements(ctx->segmentos, free);
    free(ctx);
}

void destruir_programa(t_programa *p)
{
    for (int i = 0; i < list_size(p->instrucciones); i++)
        free(list_get(p->instrucciones, i));

    list_destroy(p->instrucciones);
    free(p);
}

void cargar_programa_en_memoria(uint32_t pid, char *path)
{
    t_programa *prog = malloc(sizeof(t_programa));
    prog->pid = pid;
    prog->instrucciones = list_create();

    FILE *f = fopen(path, "r");
    if (!f)
    {
        perror("fopen");
        list_destroy(prog->instrucciones);
        free(prog);
        return;
    }

    char linea[MAX_LINE];

    while (fgets(linea, MAX_LINE, f))
    {
        linea[strcspn(linea, "\n")] = 0;
        list_add(prog->instrucciones, strdup(linea));
    }

    fclose(f);

    pthread_mutex_lock(&mutex_programas);
    list_add(programas, prog);
    pthread_mutex_unlock(&mutex_programas);
}

static uint32_t ctx_pid_buscado;

bool mismo_pid_contexto(void *elemento)
{
    t_contexto *ctx = (t_contexto *)elemento;
    return ctx->pid == ctx_pid_buscado;
}

t_contexto *contexto_buscar(uint32_t pid)
{
    pthread_mutex_lock(&mutex_contextos);

    ctx_pid_buscado = pid;
    t_contexto *ctx = list_find(contextos, mismo_pid_contexto);

    pthread_mutex_unlock(&mutex_contextos);

    return ctx;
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

bool mover_segmento_en_memory_stick(uint32_t base_vieja, uint32_t base_nueva, uint32_t tamanio)
{
    if (tamanio == 0) return true;
    if (base_vieja == base_nueva) return true;
    if (!memory_stick_conectado()) return false;

    void *buffer = malloc(tamanio);
    if (buffer == NULL) return false;

    pthread_mutex_lock(&mutex_memory_sticks);

    // Encontrar stick origen
    t_memory_stick* stick_origen = NULL;
    for (int i = 0; i < list_size(memory_sticks); i++) {
        t_memory_stick* s = list_get(memory_sticks, i);
        if (base_vieja >= s->base && base_vieja < s->base + s->tamanio) {
            stick_origen = s;
            break;
        }
    }

    // Encontrar stick destino
    t_memory_stick* stick_destino = NULL;
    for (int i = 0; i < list_size(memory_sticks); i++) {
        t_memory_stick* s = list_get(memory_sticks, i);
        if (base_nueva >= s->base && base_nueva < s->base + s->tamanio) {
            stick_destino = s;
            break;
        }
    }

    if (stick_origen == NULL || stick_destino == NULL) {
        pthread_mutex_unlock(&mutex_memory_sticks);
        free(buffer);
        return false;
    }

    int32_t operacion;
    int32_t estado;

    // Leer de origen
    uint32_t dir_local_origen = base_vieja - stick_origen->base;
    operacion = OP_LEER_MEMORIA;
    send(stick_origen->fd, &operacion, sizeof(int32_t), 0);
    send(stick_origen->fd, &dir_local_origen, sizeof(uint32_t), 0);
    send(stick_origen->fd, &tamanio, sizeof(uint32_t), 0);
    recv(stick_origen->fd, &estado, sizeof(int32_t), MSG_WAITALL);

    if (estado != 0) {
        pthread_mutex_unlock(&mutex_memory_sticks);
        free(buffer);
        return false;
    }

    recv(stick_origen->fd, buffer, tamanio, MSG_WAITALL);

    // Escribir en destino
    uint32_t dir_local_destino = base_nueva - stick_destino->base;
    operacion = OP_ESCRIBIR_MEMORIA;
    send(stick_destino->fd, &operacion, sizeof(int32_t), 0);
    send(stick_destino->fd, &dir_local_destino, sizeof(uint32_t), 0);
    send(stick_destino->fd, &tamanio, sizeof(uint32_t), 0);
    send(stick_destino->fd, buffer, tamanio, 0);
    recv(stick_destino->fd, &estado, sizeof(int32_t), MSG_WAITALL);

    pthread_mutex_unlock(&mutex_memory_sticks);
    free(buffer);
    return estado == 0;
}

void compactar_memoria()
{
    pthread_mutex_lock(&mutex_contextos);
    pthread_mutex_lock(&mutex_huecos);

    uint32_t nueva_base = 0;

    for (int i = 0; i < list_size(contextos); i++)
    {
        t_contexto *ctx = list_get(contextos, i);

        for (int j = 0; j < list_size(ctx->segmentos); j++)
        {
            t_segmento *seg = list_get(ctx->segmentos, j);

            if (!mover_segmento_en_memory_stick(seg->base, nueva_base, seg->limite))
            {
                printf("## ERROR: fallo la migracion fisica del segmento %u (PID %u) durante la compactacion. Se aborta.\n",
                       seg->id, ctx->pid);

                pthread_mutex_unlock(&mutex_huecos);
                pthread_mutex_unlock(&mutex_contextos);
                return;
            }

            seg->base = nueva_base;
            nueva_base += seg->limite;
        }
    }

    list_clean_and_destroy_elements(huecos_libres, free);

    /* Calcular memoria total de todos los Memory Sticks */
    uint32_t memoria_total = 0;

    pthread_mutex_lock(&mutex_memory_sticks);

    for (int i = 0; i < list_size(memory_sticks); i++)
    {
        t_memory_stick *stick = list_get(memory_sticks, i);
        memoria_total += stick->tamanio;
    }

    pthread_mutex_unlock(&mutex_memory_sticks);

    if (nueva_base < memoria_total)
    {
        t_hueco *h = malloc(sizeof(t_hueco));
        h->base = nueva_base;
        h->tamanio = memoria_total - nueva_base;
        list_add(huecos_libres, h);
    }

    pthread_mutex_unlock(&mutex_huecos);
    pthread_mutex_unlock(&mutex_contextos);

    printf("## Compactacion realizada\n");
}

bool menor_segmento(void *a, void *b)
{
    return ((t_segmento *)a)->base < ((t_segmento *)b)->base;
}

bool hay_espacio_contiguo(uint32_t size)
{
    for (int i = 0; i < list_size(huecos_libres); i++)
    {
        t_hueco *h = list_get(huecos_libres, i);
        if (h->tamanio >= size)
            return true;
    }
    return false;
}

int memory_stick_conectado(void) {
    return list_size(memory_sticks) > 0;
}

bool validar_segmento(t_contexto *ctx, uint32_t dir)
{
    for (int i = 0; i < list_size(ctx->segmentos); i++)
    {
        t_segmento *seg = list_get(ctx->segmentos, i);

        if (dir >= seg->base && dir < seg->base + seg->limite)
            return true;
    }
    return false;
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

    int32_t estado = 0;

    send(fd_cliente, &estado, sizeof(int32_t), 0);

    void *buffer_total = malloc(tamanio);

    uint32_t direccion_actual = direccion;
    uint32_t bytes_restantes = tamanio;
    uint32_t offset = 0;

    pthread_mutex_lock(&mutex_memory_sticks);

    while (bytes_restantes > 0)
    {
        t_memory_stick *stick = NULL;

        for (int i = 0; i < list_size(memory_sticks); i++)
        {
            t_memory_stick *s = list_get(memory_sticks, i);

            if (direccion_actual >= s->base &&
                direccion_actual < s->base + s->tamanio)
            {
                stick = s;
                break;
            }
        }

        if (stick == NULL)
        {
            pthread_mutex_unlock(&mutex_memory_sticks);

            free(buffer_total);

            estado = -1;
            send(fd_cliente, &estado, sizeof(int32_t), 0);
            return;
        }

        uint32_t dir_local = direccion_actual - stick->base;

        uint32_t disponibles = stick->tamanio - dir_local;

        uint32_t bytes_a_leer =
            (bytes_restantes < disponibles)
                ? bytes_restantes
                : disponibles;

        int32_t op = OP_LEER_MEMORIA;

        send(stick->fd, &op, sizeof(int32_t), 0);
        send(stick->fd, &dir_local, sizeof(uint32_t), 0);
        send(stick->fd, &bytes_a_leer, sizeof(uint32_t), 0);

        recv(stick->fd, &estado, sizeof(int32_t), MSG_WAITALL);

        if (estado != 0)
        {
            pthread_mutex_unlock(&mutex_memory_sticks);

            free(buffer_total);

            send(fd_cliente, &estado, sizeof(int32_t), 0);
            return;
        }

        recv(stick->fd,
             (char *)buffer_total + offset,
             bytes_a_leer,
             MSG_WAITALL);

        direccion_actual += bytes_a_leer;
        offset += bytes_a_leer;
        bytes_restantes -= bytes_a_leer;
    }

    pthread_mutex_unlock(&mutex_memory_sticks);

    send(fd_cliente, buffer_total, tamanio, 0);

    printf("## PID: %u - Lectura - Dir. Fisica: %u - Tamaño: %u\n",
           pid,
           direccion,
           tamanio);

    free(buffer_total);
}

void reenviar_escritura_a_memory_stick(int fd_cliente)
{
    uint32_t pid;
    uint32_t direccion;
    uint32_t tamanio;


    recv(fd_cliente,&pid,sizeof(uint32_t),MSG_WAITALL);
    recv(fd_cliente,&direccion,sizeof(uint32_t),MSG_WAITALL);
    recv(fd_cliente,&tamanio,sizeof(uint32_t),MSG_WAITALL);


    void *buffer = malloc(tamanio);

    recv(fd_cliente, buffer, tamanio, MSG_WAITALL);



    uint32_t direccion_actual = direccion;
    uint32_t bytes_restantes = tamanio;
    uint32_t offset = 0;


    int32_t estado = 0;



    pthread_mutex_lock(&mutex_memory_sticks);



    while(bytes_restantes > 0)
    {

        t_memory_stick *stick = NULL;


        for(int i=0;i<list_size(memory_sticks);i++)
        {
            t_memory_stick *s = list_get(memory_sticks,i);


            if(direccion_actual >= s->base &&
               direccion_actual < s->base+s->tamanio)
            {
                stick = s;
                break;
            }
        }


        if(stick == NULL)
        {
            estado=-1;
            break;
        }



        uint32_t dir_local =
            direccion_actual - stick->base;



        uint32_t disponibles =
            stick->tamanio-dir_local;



        uint32_t escribir =
            bytes_restantes < disponibles ?
            bytes_restantes :
            disponibles;



        int32_t op = OP_ESCRIBIR_MEMORIA;


        send(stick->fd,
             &op,
             sizeof(int32_t),
             0);


        send(stick->fd,
             &dir_local,
             sizeof(uint32_t),
             0);


        send(stick->fd,
             &escribir,
             sizeof(uint32_t),
             0);

        send(stick->fd,buffer+offset, escribir, 0);



        recv(stick->fd, &estado, sizeof(int32_t), MSG_WAITALL);

        if(estado!=0)
            break;



        direccion_actual += escribir;
        offset += escribir;
        bytes_restantes -= escribir;

    }

    pthread_mutex_unlock(&mutex_memory_sticks);
    send(fd_cliente, &estado, sizeof(int32_t),0);

    printf("## PID: %u - Escritura - Dir. Fisica: %u - Tamaño: %u\n",pid,direccion,tamanio);

    free(buffer);
}

void enviar_contexto(int fd, t_contexto *ctx)
{
    send(fd, &ctx->PC, sizeof(uint32_t), 0);
    send(fd, &ctx->AX, sizeof(uint8_t), 0);
    send(fd, &ctx->BX, sizeof(uint8_t), 0);
    send(fd, &ctx->CX, sizeof(uint8_t), 0);
    send(fd, &ctx->DX, sizeof(uint8_t), 0);
    send(fd, &ctx->EAX, sizeof(uint32_t), 0);
    send(fd, &ctx->EBX, sizeof(uint32_t), 0);
    send(fd, &ctx->ECX, sizeof(uint32_t), 0);
    send(fd, &ctx->EDX, sizeof(uint32_t), 0);
    send(fd, &ctx->SI, sizeof(uint32_t), 0);
    send(fd, &ctx->DI, sizeof(uint32_t), 0);

    uint32_t cantidad = list_size(ctx->segmentos);
    send(fd, &cantidad, sizeof(uint32_t), 0);

    for (int i = 0; i < cantidad; i++)
    {
        t_segmento *seg = list_get(ctx->segmentos, i);

        send(fd, &seg->id, sizeof(uint32_t), 0);
        send(fd, &seg->base, sizeof(uint32_t), 0);
        send(fd, &seg->limite, sizeof(uint32_t), 0);
}

    send(fd, &tam_max_segmento, sizeof(uint32_t), 0);
}

void recibir_contexto(int fd, t_contexto *ctx)
{
    recv(fd, &ctx->PC, sizeof(uint32_t), MSG_WAITALL);
    recv(fd, &ctx->AX, sizeof(uint8_t), MSG_WAITALL);
    recv(fd, &ctx->BX, sizeof(uint8_t), MSG_WAITALL);
    recv(fd, &ctx->CX, sizeof(uint8_t), MSG_WAITALL);
    recv(fd, &ctx->DX, sizeof(uint8_t), MSG_WAITALL);
    recv(fd, &ctx->EAX, sizeof(uint32_t), MSG_WAITALL);
    recv(fd, &ctx->EBX, sizeof(uint32_t), MSG_WAITALL);
    recv(fd, &ctx->ECX, sizeof(uint32_t), MSG_WAITALL);
    recv(fd, &ctx->EDX, sizeof(uint32_t), MSG_WAITALL);
    recv(fd, &ctx->SI, sizeof(uint32_t), MSG_WAITALL);
    recv(fd, &ctx->DI, sizeof(uint32_t), MSG_WAITALL);

    uint32_t cantidad;
    recv(fd, &cantidad, sizeof(uint32_t), MSG_WAITALL);

    list_clean_and_destroy_elements(ctx->segmentos, free);

    for (int i = 0; i < cantidad; i++)
    {
        t_segmento *seg = malloc(sizeof(t_segmento));
        recv(fd, &seg->id, sizeof(uint32_t), MSG_WAITALL);
        recv(fd, &seg->base, sizeof(uint32_t), MSG_WAITALL);
        recv(fd, &seg->limite, sizeof(uint32_t), MSG_WAITALL);
        list_add(ctx->segmentos, seg);
    }
    int32_t ok = 0;
    send(fd, &ok, sizeof(int32_t), 0);
    }

    t_hueco *seleccionar_hueco(uint32_t tamanio)
    {
    if (strcmp(algoritmo_asignacion, "BEST") == 0)
        return best_fit(tamanio);
    else
        return worst_fit(tamanio);
}



void escribir_en_swap(uint32_t bloque, void* buffer) {
    int32_t op = OP_ESCRIBIR_SWAP;

    send(fd_swap, &op, sizeof(int32_t), 0);
    send(fd_swap, &bloque, sizeof(uint32_t), 0);
    send(fd_swap, buffer, swap_block_size, 0);

    int32_t ok;
    recv(fd_swap, &ok, sizeof(int32_t), MSG_WAITALL);

    printf("## Escritura del bloque: %u\n", bloque);
}

void leer_de_swap(uint32_t bloque, void* buffer) {
    int32_t op = OP_LEER_SWAP;

    send(fd_swap, &op, sizeof(int32_t), 0);
    send(fd_swap, &bloque, sizeof(uint32_t), 0);

    recv(fd_swap, buffer, swap_block_size, MSG_WAITALL);

    printf("## Lectura del bloque: %u\n", bloque);
}


void *atender_cliente_memory(void *arg)
{
    int fd = *(int *)arg;
    free(arg);

    int32_t tipo_modulo;
    recv(fd, &tipo_modulo, sizeof(int32_t), MSG_WAITALL);

<<<<<<< HEAD
   if (tipo_modulo == MODULO_CPU) {
    printf("## CPU Conectada - FD: %d\n", fd);
} else if (tipo_modulo == MODULO_KERNELSCHEDULER) {
    printf("## Kernel Scheduler Conectado - FD del socket: %d\n", fd);
} else if (tipo_modulo == MODULO_MEMORIASTICK) {
    pthread_mutex_lock(&mutex_memory_stick);
    fd_memory_stick = fd;
    pthread_mutex_unlock(&mutex_memory_stick);
    printf("## Memory Stick Conectado - FD: %d\n", fd);
}

else if (tipo_modulo == MODULO_SWAP) {

    fd_swap = fd;

    printf("## SWAP Conectado - FD: %d\n", fd);
}

    // Respondemos OK para confirmar la conexion
=======
    if (tipo_modulo == MODULO_CPU)
    {
        printf("## CPU Conectada - FD: %d\n", fd);
    }
    else if (tipo_modulo == MODULO_KERNELSCHEDULER)
    {
        printf("## Kernel Scheduler Conectado - FD del socket: %d\n", fd);
    }
    else if (tipo_modulo == MODULO_MEMORIASTICK) {
    // Mandamos OK primero
>>>>>>> origin/ramaian
    int32_t ok = 0;
    send(fd, &ok, sizeof(int32_t), 0);

    // Recibimos el tamaño
    uint32_t tamanio_stick;
    recv(fd, &tamanio_stick, sizeof(uint32_t), MSG_WAITALL);

    // Calculamos la base sumando tamaños de sticks ya conectados
    pthread_mutex_lock(&mutex_memory_sticks);

    uint32_t base = 0;
    for (int i = 0; i < list_size(memory_sticks); i++) {
        t_memory_stick* s = list_get(memory_sticks, i);
        base += s->tamanio;
    }

    t_memory_stick* nuevo = malloc(sizeof(t_memory_stick));
    nuevo->fd = fd;
    nuevo->base = base;
    nuevo->tamanio = tamanio_stick;

    list_add(memory_sticks, nuevo);

    // Agregamos hueco
    t_hueco* hueco = malloc(sizeof(t_hueco));
    hueco->base = base;
    hueco->tamanio = tamanio_stick;

    pthread_mutex_lock(&mutex_huecos);
    list_add(huecos_libres, hueco);
    pthread_mutex_unlock(&mutex_huecos);

    pthread_mutex_unlock(&mutex_memory_sticks);

    printf("## Memory Stick de %u bytes Conectado - FD: %d\n", tamanio_stick, fd);
    return NULL; // el hilo termina, el fd queda abierto en la lista
    }
    else if (tipo_modulo == MODULO_SWAP) 
    {
    fd_swap = fd;
    printf("## SWAP Conectado - FD: %d\n", fd);
    }

    int32_t resultado_ok = 0;
    send(fd, &resultado_ok, sizeof(int32_t), 0);

    if (tipo_modulo == MODULO_MEMORIASTICK)
    {
        uint32_t tamanio_stick;
        recv(fd, &tamanio_stick, sizeof(uint32_t), MSG_WAITALL);

        t_hueco *hueco = malloc(sizeof(t_hueco));
        hueco->base = 0;
        hueco->tamanio = tamanio_stick;

        pthread_mutex_lock(&mutex_huecos);
        list_add(huecos_libres, hueco);
        pthread_mutex_unlock(&mutex_huecos);

        printf("## Memory Stick de %u bytes Conectado - FD: %d\n", tamanio_stick, fd);
    }

    while (1)
    {
        int32_t operacion;
        int r = recv(fd, &operacion, sizeof(int32_t), MSG_WAITALL);
        if (r <= 0)
            break;

<<<<<<< HEAD
        printf("Operacion recibida: %d\n", operacion);

        switch (operacion) {
=======
        printf("MEMORY: operacion recibida = %d\n", operacion);
>>>>>>> origin/ramaian

        switch (operacion)
        {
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
                strncpy(respuesta, "EXIT", MAX_LINE - 1);
            }
            else
            {
                char *instr = obtener_instruccion(pid, pc);
                strncpy(respuesta, instr, MAX_LINE - 1);
                free(instr);
            }

            printf("## PID: %u - Obtener instrucción: %u - Instrucción: %s\n", pid, pc, respuesta);
            send(fd, respuesta, MAX_LINE, 0);
            break;
        }

        case OP_ESPACIO_LIBRE:
        {
            uint32_t espacio_libre = 0;

            pthread_mutex_lock(&mutex_huecos);
            for (int i = 0; i < list_size(huecos_libres); i++)
            {
                t_hueco *hueco = list_get(huecos_libres, i);
                espacio_libre += hueco->tamanio;
            }
            pthread_mutex_unlock(&mutex_huecos);

            send(fd, &espacio_libre, sizeof(uint32_t), 0);
            printf("## Espacio libre solicitado - Respondiendo: %u bytes\n", espacio_libre);
            break;
        }

        // El Scheduler avisa que creo un proceso nuevo.
        // CONTRATO (sin cambios respecto del original): el llamador manda
        // pid (uint32_t) seguido de un buffer de EXACTAMENTE 256 bytes
        // con el path. Esto coincide con lo que ahora manda
        // avisar_proceso_creado() en kernel_scheduler/main.c. No se
        // responde ningun estado: el Scheduler no espera recv() despues
        // de mandar esta operacion.
        case OP_CREAR_PROCESO:
        {
            uint32_t pid;
            recv(fd, &pid, sizeof(uint32_t), MSG_WAITALL);

            char path[256];
            recv(fd, path, 256, MSG_WAITALL);
            path[255] = '\0';

            t_contexto *ctx = contexto_crear(pid, path);
            cargar_programa_en_memoria(pid, path);

            pthread_mutex_lock(&mutex_contextos);
            list_add(contextos, ctx);
            pthread_mutex_unlock(&mutex_contextos);

            printf("## PID: %u - Proceso Creado\n", pid);
            break;
<<<<<<< HEAD
            }
            case OP_LEER_MEMORIA: {
             reenviar_lectura_a_memory_stick(fd);
             break;
            }

            case OP_ESCRIBIR_MEMORIA: {
             reenviar_escritura_a_memory_stick(fd);
             break;
            }

            case OP_INFO_SWAP: {

                recv(fd, &swap_block_size, sizeof(int), MSG_WAITALL);
                recv(fd, &swap_total_size, sizeof(int), MSG_WAITALL);

                printf("## Info SWAP recibida\n");
                printf("BLOCK_SIZE = %d\n", swap_block_size);
                printf("SWAP_SIZE = %d\n", swap_total_size);

                break;
                }   

            char buffer[64] = "Hola desde Kernel Memory";

            escribir_en_swap(0, buffer);

            char lectura[64] = {0};

            leer_de_swap(0, lectura);

            printf("Leido desde swap: %s\n", lectura);
            
            }
=======
>>>>>>> origin/ramaian
        }

        case OP_LEER_MEMORIA:
        {
            reenviar_lectura_a_memory_stick(fd);
            break;
        }

        case OP_ESCRIBIR_MEMORIA:
        {
            reenviar_escritura_a_memory_stick(fd);
            break;
        }

        case OP_CREAR_SEGMENTO:
        {
            uint32_t pid, id_segmento, tamanio;
            recv(fd, &pid, sizeof(uint32_t), MSG_WAITALL);
            recv(fd, &id_segmento, sizeof(uint32_t), MSG_WAITALL);
            recv(fd, &tamanio, sizeof(uint32_t), MSG_WAITALL);

            t_contexto *ctx = contexto_buscar(pid);
            if (ctx == NULL)
            {
                int32_t error = -1;
                send(fd, &error, sizeof(int32_t), 0);
                break;
            }

            pthread_mutex_lock(&mutex_huecos);
            bool hay_espacio = hay_espacio_contiguo(tamanio);
            pthread_mutex_unlock(&mutex_huecos);

            if (!hay_espacio)
            {
                int32_t aviso = 1;
                send(fd, &aviso, sizeof(int32_t), 0);

                int32_t ok;
                recv(fd, &ok, sizeof(int32_t), MSG_WAITALL);

                compactar_memoria();
            }

            pthread_mutex_lock(&mutex_huecos);

            t_hueco *hueco = seleccionar_hueco(tamanio);

            if (hueco == NULL)
            {
                pthread_mutex_unlock(&mutex_huecos);
                int32_t error = -1;
                send(fd, &error, sizeof(int32_t), 0);
                break;
            }

            t_segmento *seg = malloc(sizeof(t_segmento));
            seg->id = id_segmento;
            seg->base = hueco->base;
            seg->limite = tamanio;

            hueco->base += tamanio;
            hueco->tamanio -= tamanio;

            if (hueco->tamanio == 0)
            {
                list_remove_element(huecos_libres, hueco);
                free(hueco);
            }

            pthread_mutex_unlock(&mutex_huecos);

            pthread_mutex_lock(&mutex_contextos);
            list_add(ctx->segmentos, seg);
            pthread_mutex_unlock(&mutex_contextos);

            printf("## PID: %u - Segmento Creado %u - Tamaño: %u\n", pid, id_segmento, tamanio);

            int32_t ok = 0;
            send(fd, &ok, sizeof(int32_t), 0);
            break;
        }

        case OP_OBTENER_CONTEXTO:
        {
            uint32_t pid;
            recv(fd, &pid, sizeof(uint32_t), MSG_WAITALL);
        printf("MEMORY: OP_OBTENER_CONTEXTO PID=%u\n", pid);

        t_contexto *ctx = contexto_buscar(pid);

        if (ctx == NULL) {
        printf("MEMORY: CONTEXTO NO ENCONTRADO\n");
        } else {
        printf("MEMORY: CONTEXTO ENCONTRADO PC=%u\n", ctx->PC);
        }

            int32_t ok = 0;
            send(fd, &ok, sizeof(int32_t), 0);

            enviar_contexto(fd, ctx);
            break;
        }
        
        case OP_GUARDAR_CONTEXTO:
        {
        printf("MEMORY: entrando a OP_GUARDAR_CONTEXTO\n");

            uint32_t pid;
            recv(fd, &pid, sizeof(uint32_t), MSG_WAITALL);
            t_contexto *ctx = contexto_buscar(pid);

            if (ctx == NULL)
            {
                int32_t error = -1;
                send(fd, &error, sizeof(int32_t), 0);
                break;
            }

            recibir_contexto(fd, ctx);
            printf("MEMORY: Contexto actualizado. PC=%u\n",ctx->PC);
            break;
        }

        case OP_INFO_SWAP: {
        recv(fd, &swap_block_size, sizeof(int), MSG_WAITALL);
        recv(fd, &swap_total_size, sizeof(int), MSG_WAITALL);

        printf("## Info SWAP recibida - BLOCK_SIZE=%d, SWAP_SIZE=%d\n", swap_block_size, swap_total_size);
        break;
        }

        default:
            printf("## Operacion desconocida recibida: %d\n", operacion);
            break;
        }
    }

    close(fd);
    return NULL;
}

//---------------------------//
// -------- MAIN ----------- //
//---------------------------//

int main(int argc, char *argv[])
{
    saludar("kernel_memory");

    // Listas globales
    contextos = list_create();
    programas = list_create();
    memory_sticks = list_create();
    huecos_libres = list_create();


    // Mutex
    pthread_mutex_init(&mutex_contextos, NULL);
    pthread_mutex_init(&mutex_programas, NULL);
    pthread_mutex_init(&mutex_memory_sticks, NULL);
    pthread_mutex_init(&mutex_huecos, NULL);


    // Servidor Kernel Memory
    int fd_escucha = inicServ("4444");

    if (fd_escucha == -1)
    {
        printf("Error iniciando servidor\n");
        return EXIT_FAILURE;
    }


    printf("Kernel Memory escuchando en puerto 4444\n");


    while (1)
    {
        int *fd_cliente = malloc(sizeof(int));

        *fd_cliente = accept(fd_escucha, NULL, NULL);

<<<<<<< HEAD
        printf("Nueva conexión aceptada. FD = %d\n", *fd_cliente);

        if (*fd_cliente == -1) {
=======
        if (*fd_cliente == -1)
        {
>>>>>>> origin/ramaian
            perror("accept");
            free(fd_cliente);
            continue;
        }


        pthread_t hilo;

        if (pthread_create(&hilo, NULL, atender_cliente_memory, fd_cliente) != 0)
        {
            perror("pthread_create");
            close(*fd_cliente);
            free(fd_cliente);
            continue;
        }

        pthread_detach(hilo);
    }

<<<<<<< HEAD
    return 0;
}

void escribir_en_swap(uint32_t bloque, void* buffer)
{
    int32_t op = OP_ESCRIBIR_SWAP;

    send(fd_swap, &op, sizeof(int32_t), 0);

    send(fd_swap, &bloque, sizeof(uint32_t), 0);

    send(fd_swap, buffer, swap_block_size, 0);

    int32_t ok;

    recv(fd_swap, &ok, sizeof(int32_t), MSG_WAITALL);

    printf("Bloque %u escrito en SWAP\n", bloque);
}

void leer_de_swap(uint32_t bloque, void* buffer)
{
    int32_t op = OP_LEER_SWAP;

    send(fd_swap, &op, sizeof(int32_t), 0);

    send(fd_swap, &bloque, sizeof(uint32_t), 0);

    recv(fd_swap, buffer, swap_block_size, MSG_WAITALL);

    printf("Bloque %u leído de SWAP\n", bloque);
}

=======
>>>>>>> origin/ramaian

    close(fd_escucha);

    return EXIT_SUCCESS;
}