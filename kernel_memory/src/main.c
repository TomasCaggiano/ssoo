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
#include <commons/log.h>
#include <errno.h>
#define MAX_LINE 128

// CheckPoint 3
typedef struct
{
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
t_log* logger;
typedef struct
{
    uint32_t base;
    uint32_t tamanio;
} t_hueco;

typedef struct {
    int fd;
    uint32_t base;
    uint32_t tamanio;
    uint32_t puerto;
} t_memory_stick;

uint32_t puerto_base_memory_stick = 4450;
uint32_t proximo_puerto_memory_stick = 4450;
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

typedef struct
{
    uint32_t numero;
    bool ocupado;
    uint32_t pid;
    uint32_t id_segmento;
    uint32_t indice_segmento;
} t_bloque_swap;

// =========== VARIABLES GLOBALES ================
t_list *contextos;
pthread_mutex_t mutex_contextos;

t_list *huecos_libres;
pthread_mutex_t mutex_huecos;

t_list *memory_sticks;
pthread_mutex_t mutex_memory_sticks;

int fd_swap = -1;
int swap_block_size = 0;
int swap_total_size = 0;

t_list *bloques_swap;
pthread_mutex_t mutex_swap;

// =========== CONFIG ================
uint32_t tam_max_segmento  = 256;
char algoritmo_asignacion[16] = "BEST"; // O "WORST"
uint32_t instruction_delay = 500;
uint32_t compaction_delay  = 30000;
char scripts_basepath[512] = "/home/utnso/plug-n-pray-pruebas";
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

void leer_config(const char *path_config)
{
    FILE *f = fopen(path_config, "r");

    if (!f) {
         log_error(logger,"No se pudo abrir el archivo de configuración '%s': %s",
                  path_config,strerror(errno));
        return;
    }

    char linea[512];

    while (fgets(linea, sizeof(linea), f)) {
        // Ignorar líneas vacías y comentarios
        if (linea[0] == '\n' || linea[0] == '#') continue;

        // Quitar el salto de línea
        linea[strcspn(linea, "\n")] = 0;

        char clave[256], valor[256];

        if (sscanf(linea, "%255[^=]=%255s", clave, valor) != 2) continue;

        if (strcmp(clave, "TAM_MAX_SEGMENTO") == 0) {
            tam_max_segmento = atoi(valor);
   } else if (strcmp(clave, "ALLOCATION_STRATEGY") == 0) {
            strncpy(algoritmo_asignacion, valor, sizeof(algoritmo_asignacion) - 1);
            algoritmo_asignacion[sizeof(algoritmo_asignacion) - 1] = '\0';
        } else if (strcmp(clave, "INSTRUCTION_DELAY") == 0) {
            instruction_delay = atoi(valor);
        } else if (strcmp(clave, "COMPACTION_DELAY") == 0) {
            compaction_delay = atoi(valor);
        } else if (strcmp(clave, "SCRIPTS_BASEPATH") == 0) {
            strncpy(scripts_basepath, valor, sizeof(scripts_basepath) - 1);
        }
        // LOG_LEVEL se puede agregar después cuando implementen logging
    }

    fclose(f);

    printf("CONFIG: TAM_MAX_SEGMENTO=%u\n",    tam_max_segmento);
    printf("CONFIG: ALLOCATION_STRATEGY=%s\n", algoritmo_asignacion);
    printf("CONFIG: INSTRUCTION_DELAY=%u\n",   instruction_delay);
    printf("CONFIG: COMPACTION_DELAY=%u\n",    compaction_delay);
    printf("CONFIG: SCRIPTS_BASEPATH=%s\n",    scripts_basepath);
}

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
      // Construir path completo: scripts_basepath + "/" + nombre_archivo
    t_programa *prog = malloc(sizeof(t_programa));
prog->pid = pid;
prog->instrucciones = list_create();

printf("MEMORY: intentando abrir '%s'\n", path);

FILE *f = fopen(path, "r");

if (!f)
{
    log_error(logger,
              "No se pudo abrir el archivo '%s': %s",
              path,
              strerror(errno));
    list_destroy(prog->instrucciones);
    free(prog);
    return;
}

    printf("MEMORY: archivo abierto OK, leyendo instrucciones\n");  // ← y esto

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

static bool comparar_huecos_por_base(void* a, void* b)
{
    return ((t_hueco*)a)->base < ((t_hueco*)b)->base;
}

//
void fusionar_huecos(void)
{
    if (list_size(huecos_libres) <= 1)
        return;

    list_sort(huecos_libres, comparar_huecos_por_base);

    int i = 0;

    while (i < list_size(huecos_libres) - 1)
    {
        t_hueco* actual = list_get(huecos_libres, i);
        t_hueco* siguiente = list_get(huecos_libres, i + 1);

        if (actual->base + actual->tamanio == siguiente->base)
        {
            actual->tamanio += siguiente->tamanio;

            list_remove(huecos_libres, i + 1);

            free(siguiente);

            // no incrementamos i para seguir intentando fusionar
        }
        else
        {
            i++;
        }
    }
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

            // El segmento está suspendido en SWAP.
            // No ocupa memoria principal.
            if (seg->base == UINT32_MAX)
                continue;

            if (!mover_segmento_en_memory_stick(
                    seg->base,
                    nueva_base,
                    seg->limite))
            {
                log_error(logger,"Falló la migración física del segmento %u (PID %u)",seg->id,ctx->pid);

                pthread_mutex_unlock(&mutex_huecos);
                pthread_mutex_unlock(&mutex_contextos);
                return;
            }

            seg->base = nueva_base;
            nueva_base += seg->limite;
        }
    }

    list_clean_and_destroy_elements(huecos_libres, free);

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
    printf("MEMORY: buscando hueco para %u bytes\n", size);
    printf("MEMORY: cantidad de huecos = %d\n", list_size(huecos_libres));

    for (int i = 0; i < list_size(huecos_libres); i++)
    {
        t_hueco *h = list_get(huecos_libres, i);

        printf("Hueco %d: base=%u tamaño=%u\n",
               i, h->base, h->tamanio);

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

        uint32_t dir_local = direccion_actual - stick->base;

        uint32_t disponibles = stick->tamanio-dir_local;

        uint32_t escribir = bytes_restantes < disponibles ? bytes_restantes : disponibles;

        int32_t op = OP_ESCRIBIR_MEMORIA;

        send(stick->fd, &op, sizeof(int32_t), 0);

        send(stick->fd, &dir_local, sizeof(uint32_t), 0);

        send(stick->fd, &escribir, sizeof(uint32_t), 0);

        send(stick->fd,
(char*)buffer + offset,escribir,0);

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

    printf("MEMORY: enviando %u segmentos\n", cantidad);

    for (int i = 0; i < cantidad; i++)
    {
        t_segmento *seg = list_get(ctx->segmentos, i);

        printf("MEMORY: envio segmento %u base=%u limite=%u\n",
           seg->id, seg->base, seg->limite);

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

    printf("MEMORY: CPU devolvio %u segmentos\n", cantidad);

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


// Suspender procesos del swap
void suspender_proceso(uint32_t pid)
{
    t_contexto *ctx = contexto_buscar(pid);

    if (ctx == NULL)
        return;

    pthread_mutex_lock(&mutex_contextos);
    pthread_mutex_lock(&mutex_swap);

    for (int j = 0; j < list_size(ctx->segmentos); j++)
    {
        t_segmento *seg = list_get(ctx->segmentos, j);

        uint32_t base_original = seg->base;

        int bloques_necesarios =
            (seg->limite + swap_block_size - 1) / swap_block_size;

        int bloque_inicio = -1;
        int contiguos = 0;

        // Buscar bloques contiguos libres
        for (int i = 0; i < list_size(bloques_swap); i++)
        {
            t_bloque_swap *bloque = list_get(bloques_swap, i);

            if (!bloque->ocupado)
            {
                if (contiguos == 0)
                    bloque_inicio = i;

                contiguos++;

                if (contiguos == bloques_necesarios)
                    break;
            }
            else
            {
                contiguos = 0;
                bloque_inicio = -1;
            }
        }

        if (bloque_inicio == -1)
        {
            log_error(logger,"No hay espacio en SWAP para PID %u",pid);
            continue;
        }

        void *buffer = malloc(swap_block_size);

        for (int k = 0; k < bloques_necesarios; k++)
        {
            t_bloque_swap *bloque =
                list_get(bloques_swap, bloque_inicio + k);

            bloque->ocupado = true;
            bloque->pid = pid;
            bloque->id_segmento = seg->id;
            bloque->indice_segmento = k;

            uint32_t offset = k * swap_block_size;

            uint32_t direccion_fisica =
                base_original + offset;

            uint32_t bytes =
                (offset + swap_block_size > seg->limite)
                    ? seg->limite - offset
                    : swap_block_size;

            memset(buffer, 0, swap_block_size);

            pthread_mutex_lock(&mutex_memory_sticks);

            t_memory_stick *stick = NULL;

            for (int i = 0; i < list_size(memory_sticks); i++)
            {
                t_memory_stick *s = list_get(memory_sticks, i);

                if (direccion_fisica >= s->base &&
                    direccion_fisica < s->base + s->tamanio)
                {
                    stick = s;
                    break;
                }
            }

            if (stick != NULL)
            {
                uint32_t dir_local =
                    direccion_fisica - stick->base;

                int32_t op = OP_LEER_MEMORIA;
                int32_t estado;

                send(stick->fd, &op, sizeof(int32_t), 0);
                send(stick->fd, &dir_local, sizeof(uint32_t), 0);
                send(stick->fd, &bytes, sizeof(uint32_t), 0);

                recv(stick->fd,
                     &estado,
                     sizeof(int32_t),
                     MSG_WAITALL);

                if (estado == 0)
                    recv(stick->fd,
                         buffer,
                         bytes,
                         MSG_WAITALL);
            }

            pthread_mutex_unlock(&mutex_memory_sticks);

            escribir_en_swap(bloque->numero, buffer);
        }

        free(buffer);

        // Liberar el hueco que ocupaba el segmento

        t_hueco *nuevo = malloc(sizeof(t_hueco));

        nuevo->base = base_original;
        nuevo->tamanio = seg->limite;

        pthread_mutex_lock(&mutex_huecos);
        list_add(huecos_libres, nuevo);
        pthread_mutex_unlock(&mutex_huecos);

        // Marcar como suspendido

        seg->base = UINT32_MAX;
    }

    pthread_mutex_unlock(&mutex_swap);
    pthread_mutex_unlock(&mutex_contextos);

    printf("## PID %u suspendido en SWAP\n", pid);
}

// Dessuspender procesos del swap
void dessuspender_proceso(uint32_t pid)
{
    t_contexto *ctx = contexto_buscar(pid);

    if (ctx == NULL)
        return;

    pthread_mutex_lock(&mutex_contextos);
    pthread_mutex_lock(&mutex_swap);
    pthread_mutex_lock(&mutex_huecos);

    for (int j = 0; j < list_size(ctx->segmentos); j++)
    {
        t_segmento *seg = list_get(ctx->segmentos, j);

        t_hueco *hueco = seleccionar_hueco(seg->limite);

        if (hueco == NULL)
        {
            printf("## ERROR: No hay espacio para desuspender PID %u\n",
                   pid);
            continue;
        }

        uint32_t nueva_base = hueco->base;

        hueco->base += seg->limite;
        hueco->tamanio -= seg->limite;

        if (hueco->tamanio == 0)
        {
            list_remove_element(huecos_libres, hueco);
            free(hueco);
        }

        int bloques_necesarios =
            (seg->limite + swap_block_size - 1) / swap_block_size;

        void *buffer = malloc(swap_block_size);

        for (int k = 0; k < bloques_necesarios; k++)
        {
            t_bloque_swap *bloque = NULL;

            for (int i = 0; i < list_size(bloques_swap); i++)
            {
                t_bloque_swap *b = list_get(bloques_swap, i);

                if (b->ocupado && b->pid == pid && b->id_segmento == seg->id && b->indice_segmento == k)
                {
                    bloque = b;
                    break;
                }
            }

            if (bloque == NULL)
                continue;

            leer_de_swap(bloque->numero, buffer);

            uint32_t offset = k * swap_block_size;

            uint32_t direccion_fisica =
                nueva_base + offset;

            uint32_t bytes =
                (offset + swap_block_size > seg->limite)
                    ? seg->limite - offset
                    : swap_block_size;

            pthread_mutex_lock(&mutex_memory_sticks);

            t_memory_stick *stick = NULL;

            for (int i = 0; i < list_size(memory_sticks); i++)
            {
                t_memory_stick *s = list_get(memory_sticks, i);

                if (direccion_fisica >= s->base &&
                    direccion_fisica < s->base + s->tamanio)
                {
                    stick = s;
                    break;
                }
            }

            if (stick != NULL)
            {
                uint32_t dir_local =
                    direccion_fisica - stick->base;

                int32_t op = OP_ESCRIBIR_MEMORIA;
                int32_t estado;

                send(stick->fd, &op, sizeof(int32_t), 0);
                send(stick->fd, &dir_local, sizeof(uint32_t), 0);
                send(stick->fd, &bytes, sizeof(uint32_t), 0);
                send(stick->fd, buffer, bytes, 0);

                recv(stick->fd,
                     &estado,
                     sizeof(int32_t),
                     MSG_WAITALL);
            }

            pthread_mutex_unlock(&mutex_memory_sticks);

            bloque->ocupado = false;
            bloque->pid = 0;
            bloque->id_segmento = 0;
            bloque->indice_segmento = 0;
        }

        free(buffer);

        seg->base = nueva_base;
    }

    pthread_mutex_unlock(&mutex_huecos);
    pthread_mutex_unlock(&mutex_swap);
    pthread_mutex_unlock(&mutex_contextos);

    printf("## PID %u restaurado desde SWAP\n", pid);
}


void *atender_cliente_memory(void *arg)
{
    int fd = *(int *)arg;
    free(arg);

    int32_t tipo_modulo;
    recv(fd, &tipo_modulo, sizeof(int32_t), MSG_WAITALL);

    if (tipo_modulo == MODULO_CPU) {
        log_info(logger, "## CPU Conectada - FD: %d", fd);
        int32_t ok = 0;
        send(fd, &ok, sizeof(int32_t), 0);
    }
    else if (tipo_modulo == MODULO_KERNELSCHEDULER) {
        log_info(logger, "## Kernel Scheduler Conectado - FD del socket: %d", fd);
        int32_t ok = 0;
        send(fd, &ok, sizeof(int32_t), 0);
    }
    else if (tipo_modulo == MODULO_MEMORIASTICK) {
        int32_t ok = 0;
        send(fd, &ok, sizeof(int32_t), 0);

        uint32_t tamanio_stick;
        if (recv(fd, &tamanio_stick, sizeof(uint32_t), MSG_WAITALL) <= 0) {
            close(fd);
            return NULL;
        }

        pthread_mutex_lock(&mutex_memory_sticks);
        uint32_t base = 0;
        for (int i = 0; i < list_size(memory_sticks); i++) {
            t_memory_stick* s = list_get(memory_sticks, i);
            base += s->tamanio;
        }

        uint32_t puerto_asignado = proximo_puerto_memory_stick;
        proximo_puerto_memory_stick++;

        t_memory_stick* nuevo = malloc(sizeof(t_memory_stick));
        nuevo->fd = fd;
        nuevo->base = base;
        nuevo->tamanio = tamanio_stick;
        nuevo->puerto = puerto_asignado;
        list_add(memory_sticks, nuevo);

        t_hueco* hueco = malloc(sizeof(t_hueco));
        hueco->base = base;
        hueco->tamanio = tamanio_stick;

        pthread_mutex_lock(&mutex_huecos);
        list_add(huecos_libres, hueco);
        fusionar_huecos();
        pthread_mutex_unlock(&mutex_huecos);
        pthread_mutex_unlock(&mutex_memory_sticks);

        send(fd, &puerto_asignado, sizeof(uint32_t), 0);

        log_info(logger,"## Memory Stick de %u bytes Conectada - Puerto: %u",tamanio_stick,puerto_asignado);
    }
    else if (tipo_modulo == MODULO_SWAP) {
        fd_swap = fd;
        log_info(logger, "## SWAP Conectado - FD: %d", fd);
        int32_t ok = 0;
        send(fd, &ok, sizeof(int32_t), 0);
    }

    while (1)
    {
        int32_t operacion;
        int r = recv(fd, &operacion, sizeof(int32_t), MSG_WAITALL);
        if (r <= 0)
            break;

        log_debug(logger, "Operación recibida = %d", operacion);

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
        printf("MEMORY: ENTRE A OP_CREAR_PROCESO\n");

        uint32_t pid;
        recv(fd, &pid, sizeof(uint32_t), MSG_WAITALL);

        char path[256];
        recv(fd, path, 256, MSG_WAITALL);

        path[255] = '\0';

        printf("MEMORY: pid=%u path=%s\n", pid, path);


        t_contexto *ctx = contexto_crear(pid, path);

        cargar_programa_en_memoria(pid, path);


        pthread_mutex_lock(&mutex_contextos);
        list_add(contextos, ctx);
        pthread_mutex_unlock(&mutex_contextos);


        printf("MEMORY: PROCESO %u CREADO\n", pid);


        // NUEVO
        int32_t ok = 0;
        send(fd, &ok, sizeof(int32_t), 0);

        printf("MEMORY: OK enviado al Scheduler\n");


        break;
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

            /* Enviar resultado */
            int32_t ok = 0;
            send(fd, &ok, sizeof(int32_t), 0);

            /* Enviar el segmento creado */
            send(fd, &seg->id, sizeof(uint32_t), 0);
            send(fd, &seg->base, sizeof(uint32_t), 0);
            send(fd, &seg->limite, sizeof(uint32_t), 0);

            break;
        }

        case OP_OBTENER_CONTEXTO:
        {
            printf("MEMORY: ENTRE A OP_OBTENER_CONTEXTO\n");

            uint32_t pid;
            recv(fd, &pid, sizeof(uint32_t), MSG_WAITALL);

            log_debug(logger, "PID solicitado = %u", pid);

            t_contexto *ctx = contexto_buscar(pid);

            if(ctx == NULL){
                printf("MEMORY: CONTEXTO NO ENCONTRADO\n");

                int32_t error = -1;
                send(fd, &error, sizeof(int32_t), 0);
                break;
            }

            log_debug(logger, "Contexto encontrado");

            int32_t ok = 0;
            send(fd, &ok, sizeof(int32_t), 0);

            enviar_contexto(fd, ctx);

            break;
        }

        case OP_GUARDAR_CONTEXTO:
        {
            log_debug(logger, "Entrando a OP_GUARDAR_CONTEXTO");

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

            printf("MEMORY: Contexto actualizado. PC=%u\n", ctx->PC);

            // recibir_contexto() ya envía el OK a la CPU.
            // No enviar otro send() acá.

            break;
        }

        case OP_ELIMINAR_SEGMENTO:
        {
            uint32_t pid;
            uint32_t id_segmento;

            recv(fd, &pid, sizeof(uint32_t), MSG_WAITALL);
            recv(fd, &id_segmento, sizeof(uint32_t), MSG_WAITALL);

            t_contexto *ctx = contexto_buscar(pid);

            if (ctx == NULL)
            {
                int32_t error = -1;
                send(fd, &error, sizeof(int32_t), 0);
                break;
            }

            pthread_mutex_lock(&mutex_contextos);

            t_segmento *seg = NULL;

            for (int i = 0; i < list_size(ctx->segmentos); i++)
            {
                t_segmento *aux = list_get(ctx->segmentos, i);

                if (aux->id == id_segmento)
                {
                    seg = list_remove(ctx->segmentos, i);
                    break;
                }
            }

            pthread_mutex_unlock(&mutex_contextos);

            if (seg == NULL)
            {
                int32_t error = -1;
                send(fd, &error, sizeof(int32_t), 0);
                break;
            }

            pthread_mutex_lock(&mutex_huecos);

            t_hueco *hueco = malloc(sizeof(t_hueco));
            hueco->base = seg->base;
            hueco->tamanio = seg->limite;

            printf("MEMORY: Hueco liberado base=%u tamaño=%u\n", hueco->base, hueco->tamanio);
            
            list_add(huecos_libres, hueco);

            fusionar_huecos();

            // Si después implementás fusionar_huecos(), llamala acá.
            // fusionar_huecos();

            pthread_mutex_unlock(&mutex_huecos);

            printf("## PID: %u - Segmento Eliminado %u\n",
                pid, id_segmento);

            free(seg);

            int32_t ok = 0;
            send(fd, &ok, sizeof(int32_t), 0);

            break;
        }

        case OP_INFO_SWAP:
        {
        recv(fd, &swap_block_size, sizeof(int), MSG_WAITALL);
        recv(fd, &swap_total_size, sizeof(int), MSG_WAITALL);

        pthread_mutex_lock(&mutex_swap);

        list_clean_and_destroy_elements(bloques_swap, free);

        uint32_t cantidad_bloques = swap_total_size / swap_block_size;

        for (uint32_t i = 0; i < cantidad_bloques; i++)
        {
            t_bloque_swap *bloque = malloc(sizeof(t_bloque_swap));

            bloque->numero = i;
            bloque->ocupado = false;
            bloque->pid = 0;
            bloque->id_segmento = 0;
            bloque->indice_segmento = 0;

            list_add(bloques_swap, bloque);
        }

        pthread_mutex_unlock(&mutex_swap);

        printf("## Info SWAP recibida - BLOCK_SIZE=%d, SWAP_SIZE=%d\n",
            swap_block_size,
            swap_total_size);

        printf("## Bloques de SWAP inicializados: %u\n",
            cantidad_bloques);

        break;
        }   

        case OP_OBTENER_MEMORY_STICKS: {
                pthread_mutex_lock(&mutex_memory_sticks);

                uint32_t cantidad = list_size(memory_sticks);

                send(fd, &cantidad, sizeof(uint32_t), 0);

                for (uint32_t i = 0; i < cantidad; i++) {
                    t_memory_stick* stick = list_get(memory_sticks, i);

                    send(fd, &stick->base, sizeof(uint32_t), 0);
                    send(fd, &stick->tamanio, sizeof(uint32_t), 0);
                    send(fd, &stick->puerto, sizeof(uint32_t), 0);
                }

                pthread_mutex_unlock(&mutex_memory_sticks);

                printf("Le dimos todos los sticks a la golosa del CPU\n");

                break;
             }

        case OP_SUSPENDER_PROCESO: {
            uint32_t pid;
            recv(fd, &pid, sizeof(uint32_t), MSG_WAITALL);
            suspender_proceso(pid);
            int32_t ok = 0;
            send(fd, &ok, sizeof(int32_t), 0);
            break;
        }   

        case OP_DESSUSPENDER_PROCESO: {
            uint32_t pid;
            recv(fd, &pid, sizeof(uint32_t), MSG_WAITALL);
            dessuspender_proceso(pid);
            int32_t ok = 0;
            send(fd, &ok, sizeof(int32_t), 0);
            break;
        }

        case OP_FINALIZAR_PROCESO: {

            uint32_t pid;
            recv(fd, &pid, sizeof(uint32_t), MSG_WAITALL);

            t_contexto* ctx = contexto_buscar(pid);
            if (ctx == NULL) {
                int32_t error = -1;
                send(fd, &error, sizeof(int32_t), 0);
                break;
            }

            pthread_mutex_lock(&mutex_contextos);
            pthread_mutex_lock(&mutex_huecos);

            // Liberar todos los segmentos como huecos
            for (int i = 0; i < list_size(ctx->segmentos); i++) {
                t_segmento* seg = list_get(ctx->segmentos, i);
                t_hueco* hueco = malloc(sizeof(t_hueco));
                hueco->base = seg->base;
                hueco->tamanio = seg->limite;
                list_add(huecos_libres, hueco);
            }

            pthread_mutex_unlock(&mutex_huecos);

            // Eliminar el contexto
            list_remove_element(contextos, ctx);
            list_destroy_and_destroy_elements(ctx->segmentos, free);
            free(ctx->path);
            free(ctx);

            pthread_mutex_unlock(&mutex_contextos);

            printf("## PID: %u - Proceso Finalizado\n", pid);

            int32_t ok = 0;
            send(fd, &ok, sizeof(int32_t), 0);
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
    logger = log_create("kernel_memory.log", "KERNEL_MEMORY", true, LOG_LEVEL_INFO);

if (logger == NULL) {
    printf("No se pudo crear el logger\n");
    return EXIT_FAILURE;
}
    if (argc < 2) {
        log_error(logger, "Uso: %s <path_config>", argv[0]);
        return EXIT_FAILURE;
    }


    leer_config(argv[1]);

    // Listas globales
    contextos = list_create();
    programas = list_create();
    memory_sticks = list_create();
    huecos_libres = list_create();
    bloques_swap = list_create();


    // Mutex
    pthread_mutex_init(&mutex_contextos, NULL);
    pthread_mutex_init(&mutex_programas, NULL);
    pthread_mutex_init(&mutex_memory_sticks, NULL);
    pthread_mutex_init(&mutex_huecos, NULL);
    pthread_mutex_init(&mutex_swap, NULL);


    // Servidor Kernel Memory
    int fd_escucha = inicServ("4444");

    if (fd_escucha == -1)
    {
        printf("Error iniciando servidor\n");
        return EXIT_FAILURE;
    }
log_info(logger, "Kernel Memory escuchando en puerto 4444");
    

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
    
    close(fd_escucha);
    log_destroy(logger);
    return EXIT_SUCCESS;
}