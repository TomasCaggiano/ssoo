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
#include <signal.h>
#include "protocolo_cpu.h"
#define MAX_LINE 128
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
    uint32_t numero_bloque;
    uint32_t bytes_validos;
} t_bloque_swap;

typedef struct
{
    uint32_t id_segmento;
    uint32_t tamanio;
    t_list* bloques;
} t_segmento_suspendido;

typedef struct
{
    uint32_t pid;
    t_list* segmentos;
} t_proceso_suspendido;



// =========== VARIABLES GLOBALES ================
t_list *contextos;
pthread_mutex_t mutex_contextos;

t_list *huecos_libres;
pthread_mutex_t mutex_huecos;
pthread_mutex_t mutex_compactacion_global;
t_list *memory_sticks;
pthread_mutex_t mutex_memory_sticks;

int fd_swap = -1;
int swap_block_size = 0;
int swap_total_size = 0;

int cantidad_bloques_swap = 0;
bool* bloques_swap_ocupados = NULL;

t_list* procesos_suspendidos;

pthread_mutex_t mutex_bloques_swap;
pthread_mutex_t mutex_procesos_suspendidos;
pthread_mutex_t mutex_socket_swap;

// =========== CONFIG ================
uint32_t tam_max_segmento  = 256;
char algoritmo_asignacion[16] = "BEST"; // O "WORST"
uint32_t instruction_delay = 500;
uint32_t compaction_delay  = 30000;
char scripts_basepath[512] = "/home/utnso/plug-n-pray-pruebas";
//================================================

int leer_memoria_interna(uint32_t direccion, uint32_t tamanio, void* buffer);
int escribir_memoria_interna(uint32_t direccion, uint32_t tamanio, void* buffer);
int memory_stick_conectado(void);
void escribir_en_swap(uint32_t bloque, void* buffer);
void leer_de_swap(uint32_t bloque, void* buffer);
int fd_kernel_scheduler = -1;  // se asigna cuando el Scheduler se conecta
int fd_scheduler_compactacion = -1;
pthread_mutex_t mutex_scheduler_compactacion = PTHREAD_MUTEX_INITIALIZER;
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
void notificar_bsod_y_morir(t_memory_stick* stick);
void avisar_scheduler_memoria_liberada(void); 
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

        if (strcmp(clave, "SEGMENT_MAX_SIZE") == 0) {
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

    log_info(logger, "CONFIG: TAM_MAX_SEGMENTO=%u\n",    tam_max_segmento);
    log_info(logger, "CONFIG: ALLOCATION_STRATEGY=%s\n", algoritmo_asignacion);
    log_info(logger, "CONFIG: INSTRUCTION_DELAY=%u\n",   instruction_delay);
    log_info(logger, "CONFIG: COMPACTION_DELAY=%u\n",    compaction_delay);
    log_info(logger, "CONFIG: SCRIPTS_BASEPATH=%s\n",    scripts_basepath);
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
    t_programa *prog = malloc(sizeof(t_programa));

    prog->pid = pid;
    prog->instrucciones = list_create();

    char ruta_completa[1024];

    snprintf(ruta_completa,
             sizeof(ruta_completa),
             "%s/%s",
             scripts_basepath,
             path);

    log_info(logger, "MEMORY: intentando abrir '%s'\n",
           ruta_completa);

    FILE *f = fopen(ruta_completa, "r");

    if (!f)
    {
        log_error(logger,
                  "No se pudo abrir '%s'",
                  ruta_completa);

        list_destroy(prog->instrucciones);
        free(prog);
        return;
    }

    char linea[MAX_LINE];

    while (fgets(linea, MAX_LINE, f))
    {
        linea[strcspn(linea, "\n")] = '\0';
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
    log_info(logger, "COMPACTACION: moviendo segmento base_vieja=%u base_nueva=%u tam=%u",
             base_vieja, base_nueva, tamanio);

    if (tamanio == 0) return true;
    if (base_vieja == base_nueva) return true;
    if (!memory_stick_conectado()) return false;

    void *buffer = malloc(tamanio);
    if (buffer == NULL) return false;

    // leer_memoria_interna / escribir_memoria_interna YA parten la
    // operacion en varios Memory Sticks si el rango lo requiere (ver
    // reenviar_lectura_a_memory_stick / reenviar_escritura_a_memory_stick,
    // que usan la misma logica). La version anterior de esta funcion
    // buscaba un UNICO stick para origen y otro para destino, lo que
    // rompia si el segmento cruzaba el limite de un stick individual
    // (como en este caso: 32 bytes escritos en un stick de 16).
    int resultado_lectura = leer_memoria_interna(base_vieja, tamanio, buffer);

    if (resultado_lectura != 0) {
        free(buffer);
        return false;
    }

    int resultado_escritura = escribir_memoria_interna(base_nueva, tamanio, buffer);

    free(buffer);

    return resultado_escritura == 0;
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

   
    usleep(compaction_delay * 1000);   // esperar el delay configurado
   avisar_scheduler_memoria_liberada(); 
}

bool menor_segmento(void *a, void *b)
{
    return ((t_segmento *)a)->base < ((t_segmento *)b)->base;
}

bool hay_espacio_contiguo(uint32_t size)
{
    log_info(logger, "MEMORY: buscando hueco para %u bytes\n", size);
    log_info(logger, "MEMORY: cantidad de huecos = %d\n", list_size(huecos_libres));

    for (int i = 0; i < list_size(huecos_libres); i++)
    {
        t_hueco *h = list_get(huecos_libres, i);

        log_info(logger, "Hueco %d: base=%u tamaño=%u\n",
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

        if (send(stick->fd, &op, sizeof(int32_t), 0) <= 0) {
            t_memory_stick copia = *stick;
            pthread_mutex_unlock(&mutex_memory_sticks);
            free(buffer_total);
            notificar_bsod_y_morir(&copia);
        }
        send(stick->fd, &dir_local, sizeof(uint32_t), 0);
        send(stick->fd, &bytes_a_leer, sizeof(uint32_t), 0);

        if (recv(stick->fd, &estado, sizeof(int32_t), MSG_WAITALL) <= 0) {
            t_memory_stick copia = *stick;
            pthread_mutex_unlock(&mutex_memory_sticks);
            free(buffer_total);
            notificar_bsod_y_morir(&copia);
        }

        if (estado != 0)
        {
            pthread_mutex_unlock(&mutex_memory_sticks);
            free(buffer_total);
            send(fd_cliente, &estado, sizeof(int32_t), 0);
            return;
        }

        if (recv(stick->fd, (char *)buffer_total + offset, bytes_a_leer, MSG_WAITALL) <= 0) {
            t_memory_stick copia = *stick;
            pthread_mutex_unlock(&mutex_memory_sticks);
            free(buffer_total);
            notificar_bsod_y_morir(&copia);
        }
        direccion_actual += bytes_a_leer;
        offset += bytes_a_leer;
        bytes_restantes -= bytes_a_leer;
    }

    pthread_mutex_unlock(&mutex_memory_sticks);

    send(fd_cliente, buffer_total, tamanio, 0);

    log_info(logger, "## PID: %u - Lectura - Dir. Fisica: %u - Tamaño: %u\n",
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

        if (send(stick->fd, &op, sizeof(int32_t), 0) <= 0) {
            t_memory_stick copia = *stick;
            pthread_mutex_unlock(&mutex_memory_sticks);
            free(buffer);
            notificar_bsod_y_morir(&copia);
        }
        send(stick->fd, &dir_local, sizeof(uint32_t), 0);
        send(stick->fd, &escribir, sizeof(uint32_t), 0);
        if (send(stick->fd, (char*)buffer + offset, escribir, 0) <= 0) {
            t_memory_stick copia = *stick;
            pthread_mutex_unlock(&mutex_memory_sticks);
            free(buffer);
            notificar_bsod_y_morir(&copia);
        }

        if (recv(stick->fd, &estado, sizeof(int32_t), MSG_WAITALL) <= 0) {
            t_memory_stick copia = *stick;
            pthread_mutex_unlock(&mutex_memory_sticks);
            free(buffer);
            notificar_bsod_y_morir(&copia);
        }

        if(estado!=0)
            break;

        direccion_actual += escribir;
        offset += escribir;
        bytes_restantes -= escribir;

    }

    pthread_mutex_unlock(&mutex_memory_sticks);
    send(fd_cliente, &estado, sizeof(int32_t),0);

    log_info(logger, "## PID: %u - Escritura - Dir. Fisica: %u - Tamaño: %u\n",pid,direccion,tamanio);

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
    log_info(logger, "MEMORY: envia -> PID=%u AX=%u PC=%u\n",
       ctx->pid, ctx->AX, ctx->PC);
    uint32_t cantidad = list_size(ctx->segmentos);
    send(fd, &cantidad, sizeof(uint32_t), 0);

    log_info(logger, "MEMORY: enviando %u segmentos\n", cantidad);

    for (int i = 0; i < cantidad; i++)
    {
        t_segmento *seg = list_get(ctx->segmentos, i);

        log_info(logger, "MEMORY: envio segmento %u base=%u limite=%u\n",
           seg->id, seg->base, seg->limite);

        send(fd, &seg->id, sizeof(uint32_t), 0);
        send(fd, &seg->base, sizeof(uint32_t), 0);
        send(fd, &seg->limite, sizeof(uint32_t), 0);
}

    send(fd, &tam_max_segmento, sizeof(uint32_t), 0);
    send(fd, &instruction_delay, sizeof(uint32_t), 0);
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
    log_info(logger, "MEMORY: recibe -> PID=%u AX=%u PC=%u\n",
       ctx->pid, ctx->AX, ctx->PC);
    uint32_t cantidad;
    recv(fd, &cantidad, sizeof(uint32_t), MSG_WAITALL);

    log_info(logger, "MEMORY: CPU devolvio %u segmentos\n", cantidad);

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
    pthread_mutex_lock(&mutex_socket_swap);
    int32_t op = OP_ESCRIBIR_SWAP;
    send(fd_swap, &op, sizeof(int32_t), 0);
    send(fd_swap, &bloque, sizeof(uint32_t), 0);
    send(fd_swap, buffer, swap_block_size, 0);

    int32_t ok;
    recv(fd_swap, &ok, sizeof(int32_t), MSG_WAITALL);
    pthread_mutex_unlock(&mutex_socket_swap);

    log_info(logger, "## Escritura del bloque: %u\n", bloque);
}

int leer_memoria_interna(uint32_t direccion, uint32_t tamanio, void* buffer)
{
    uint32_t direccion_actual = direccion;
    uint32_t bytes_restantes = tamanio;
    uint32_t offset = 0;

    pthread_mutex_lock(&mutex_memory_sticks);

    while(bytes_restantes > 0)
    {
        t_memory_stick* stick = NULL;
        for(int i = 0; i < list_size(memory_sticks); i++) {
            t_memory_stick* actual = list_get(memory_sticks, i);
            if(direccion_actual >= actual->base && direccion_actual < actual->base + actual->tamanio) {
                stick = actual;
                break;
            }
        }

        if(stick == NULL) {
            pthread_mutex_unlock(&mutex_memory_sticks);
            return -1;
        }

        uint32_t direccion_local = direccion_actual - stick->base;
        uint32_t disponibles = stick->tamanio - direccion_local;
        uint32_t bytes_a_leer = bytes_restantes < disponibles ? bytes_restantes : disponibles;

        int32_t operacion = OP_LEER_MEMORIA;

        if (send(stick->fd, &operacion, sizeof(int32_t), 0) <= 0) {
            t_memory_stick copia = *stick;
            pthread_mutex_unlock(&mutex_memory_sticks);
            notificar_bsod_y_morir(&copia);
        }
        send(stick->fd, &direccion_local, sizeof(uint32_t), 0);
        send(stick->fd, &bytes_a_leer, sizeof(uint32_t), 0);

        int32_t estado;
        if (recv(stick->fd, &estado, sizeof(int32_t), MSG_WAITALL) <= 0) {
            t_memory_stick copia = *stick;
            pthread_mutex_unlock(&mutex_memory_sticks);
            notificar_bsod_y_morir(&copia);
        }

        if(estado != 0) {
            pthread_mutex_unlock(&mutex_memory_sticks);
            return -1;
        }

        if (recv(stick->fd, (char*)buffer + offset, bytes_a_leer, MSG_WAITALL) <= 0) {
            t_memory_stick copia = *stick;
            pthread_mutex_unlock(&mutex_memory_sticks);
            notificar_bsod_y_morir(&copia);
        }

        direccion_actual += bytes_a_leer;
        offset += bytes_a_leer;
        bytes_restantes -= bytes_a_leer;
    }

    pthread_mutex_unlock(&mutex_memory_sticks);
    return 0;
}

int escribir_memoria_interna(uint32_t direccion, uint32_t tamanio, void* buffer)
{
    uint32_t direccion_actual = direccion;
    uint32_t bytes_restantes = tamanio;
    uint32_t offset = 0;

    pthread_mutex_lock(&mutex_memory_sticks);

    while(bytes_restantes > 0)
    {
        t_memory_stick* stick = NULL;
        for(int i = 0; i < list_size(memory_sticks); i++) {
            t_memory_stick* actual = list_get(memory_sticks, i);
            if(direccion_actual >= actual->base && direccion_actual < actual->base + actual->tamanio) {
                stick = actual;
                break;
            }
        }

        if(stick == NULL) {
            pthread_mutex_unlock(&mutex_memory_sticks);
            return -1;
        }

        uint32_t direccion_local = direccion_actual - stick->base;
        uint32_t disponibles = stick->tamanio - direccion_local;
        uint32_t bytes_a_escribir = bytes_restantes < disponibles ? bytes_restantes : disponibles;

        int32_t operacion = OP_ESCRIBIR_MEMORIA;

        if (send(stick->fd, &operacion, sizeof(int32_t), 0) <= 0) {
            t_memory_stick copia = *stick;
            pthread_mutex_unlock(&mutex_memory_sticks);
            notificar_bsod_y_morir(&copia);
        }
        send(stick->fd, &direccion_local, sizeof(uint32_t), 0);
        send(stick->fd, &bytes_a_escribir, sizeof(uint32_t), 0);
        if (send(stick->fd, (char*)buffer + offset, bytes_a_escribir, 0) <= 0) {
            t_memory_stick copia = *stick;
            pthread_mutex_unlock(&mutex_memory_sticks);
            notificar_bsod_y_morir(&copia);
        }

        int32_t estado;
        if (recv(stick->fd, &estado, sizeof(int32_t), MSG_WAITALL) <= 0) {
            t_memory_stick copia = *stick;
            pthread_mutex_unlock(&mutex_memory_sticks);
            notificar_bsod_y_morir(&copia);
        }

        if(estado != 0) {
            pthread_mutex_unlock(&mutex_memory_sticks);
            return -1;
        }

        direccion_actual += bytes_a_escribir;
        offset += bytes_a_escribir;
        bytes_restantes -= bytes_a_escribir;
    }

    pthread_mutex_unlock(&mutex_memory_sticks);
    return 0;
}

void leer_de_swap(uint32_t bloque, void* buffer) {
    pthread_mutex_lock(&mutex_socket_swap);
    int32_t op = OP_LEER_SWAP;
    send(fd_swap, &op, sizeof(int32_t), 0);
    send(fd_swap, &bloque, sizeof(uint32_t), 0);
    recv(fd_swap, buffer, swap_block_size, MSG_WAITALL);
    pthread_mutex_unlock(&mutex_socket_swap);

    log_info(logger, "## Lectura del bloque: %u\n", bloque);
}

int reservar_bloque_swap(void)
{
    int bloque_encontrado = -1;

    pthread_mutex_lock(&mutex_bloques_swap);

    for(int i = 0; i < cantidad_bloques_swap; i++)
    {
        if(!bloques_swap_ocupados[i])
        {
            bloques_swap_ocupados[i] = true;
            bloque_encontrado = i;
            break;
        }
    }

    pthread_mutex_unlock(&mutex_bloques_swap);

    return bloque_encontrado;
}

void liberar_bloque_swap(uint32_t numero_bloque)
{
    pthread_mutex_lock(&mutex_bloques_swap);

    if(numero_bloque < (uint32_t)cantidad_bloques_swap)
    {
        bloques_swap_ocupados[numero_bloque] = false;
    }

    pthread_mutex_unlock(&mutex_bloques_swap);
}

int contar_bloques_libres_swap(void)
{
    int cantidad_libres = 0;

    pthread_mutex_lock(&mutex_bloques_swap);

    for(int i = 0; i < cantidad_bloques_swap; i++)
    {
        if(!bloques_swap_ocupados[i])
        {
            cantidad_libres++;
        }
    }

    pthread_mutex_unlock(&mutex_bloques_swap);

    return cantidad_libres;
}

int proceso_esta_suspendido(uint32_t pid)
{
    int encontrado = 0;
    pthread_mutex_lock(&mutex_procesos_suspendidos);
    for(int i = 0; i < list_size(procesos_suspendidos); i++)
    {
        t_proceso_suspendido* proceso = list_get(procesos_suspendidos, i);
        if(proceso->pid == pid) { encontrado = 1; break; }
    }
    pthread_mutex_unlock(&mutex_procesos_suspendidos);
    return encontrado;
}

t_proceso_suspendido* buscar_proceso_suspendido(uint32_t pid)
{
    t_proceso_suspendido* encontrado = NULL;
    pthread_mutex_lock(&mutex_procesos_suspendidos);
    for(int i = 0; i < list_size(procesos_suspendidos); i++)
    {
        t_proceso_suspendido* proceso = list_get(procesos_suspendidos, i);
        if(proceso->pid == pid) { encontrado = proceso; break; }
    }
    pthread_mutex_unlock(&mutex_procesos_suspendidos);
    return encontrado;
}

void destruir_bloque_suspendido(void* elemento)
{
    t_bloque_swap* bloque = (t_bloque_swap*) elemento;
    liberar_bloque_swap(bloque->numero_bloque);
    free(bloque);
}

void destruir_segmento_suspendido(void* elemento)
{
    t_segmento_suspendido* segmento = (t_segmento_suspendido*) elemento;
    list_destroy_and_destroy_elements(segmento->bloques, destruir_bloque_suspendido);
    free(segmento);
}

void destruir_proceso_suspendido(void* elemento)
{
    t_proceso_suspendido* proceso = (t_proceso_suspendido*) elemento;
    list_destroy_and_destroy_elements(proceso->segmentos, destruir_segmento_suspendido);
    free(proceso);
}

bool hueco_esta_antes(void* primero, void* segundo)
{
    t_hueco* h1 = primero;
    t_hueco* h2 = segundo;
    return h1->base < h2->base;
}

void consolidar_huecos_libres(void)
{
    list_sort(huecos_libres, hueco_esta_antes);
    int i = 0;
    while(i < list_size(huecos_libres) - 1)
    {
        t_hueco* actual = list_get(huecos_libres, i);
        t_hueco* siguiente = list_get(huecos_libres, i + 1);
        uint32_t fin_actual = actual->base + actual->tamanio;
        if(fin_actual >= siguiente->base)
        {
            uint32_t fin_siguiente = siguiente->base + siguiente->tamanio;
            uint32_t nuevo_fin = fin_actual > fin_siguiente ? fin_actual : fin_siguiente;
            actual->tamanio = nuevo_fin - actual->base;
            list_remove(huecos_libres, i + 1);
            free(siguiente);
        }
        else { i++; }
    }
}

int reservar_espacio_fisico(uint32_t tamanio, uint32_t* base)
{
    if(tamanio == 0) { *base = 0; return 0; }

    for(int intento = 0; intento < 2; intento++)
    {
        pthread_mutex_lock(&mutex_huecos);
        t_hueco* hueco = seleccionar_hueco(tamanio);

        if(hueco != NULL)
        {
            *base = hueco->base;
            hueco->base += tamanio;
            hueco->tamanio -= tamanio;

            if(hueco->tamanio == 0)
            {
                list_remove_element(huecos_libres, hueco);
                free(hueco);
            }
            pthread_mutex_unlock(&mutex_huecos);
            return 0;
        }
        pthread_mutex_unlock(&mutex_huecos);

        if(intento == 0) {
            pthread_mutex_lock(&mutex_compactacion_global);
            compactar_memoria();
            pthread_mutex_unlock(&mutex_compactacion_global);
        }
    }
    return -1;
}

void liberar_segmentos_restaurados(t_list* segmentos)
{
    pthread_mutex_lock(&mutex_huecos);
    for(int i = 0; i < list_size(segmentos); i++)
    {
        t_segmento* segmento = list_get(segmentos, i);
        if(segmento->limite > 0)
        {
            t_hueco* hueco = malloc(sizeof(t_hueco));
            if(hueco != NULL)
            {
                hueco->base = segmento->base;
                hueco->tamanio = segmento->limite;
                list_add(huecos_libres, hueco);
            }
        }
    }
    consolidar_huecos_libres();
    pthread_mutex_unlock(&mutex_huecos);
    list_destroy_and_destroy_elements(segmentos, free);
}

// Suspender procesos del swap
int suspender_proceso_en_swap(uint32_t pid)
{
    if(fd_swap == -1)
    {
        log_info(logger, "## Error suspendiendo PID %u: SWAP no conectado\n", pid);
        return -1;
    }

    if(swap_block_size <= 0 || bloques_swap_ocupados == NULL)
    {
        log_info(logger, "## Error suspendiendo PID %u: SWAP no inicializado\n", pid);
        return -1;
    }

    if(proceso_esta_suspendido(pid))
    {
        log_info(logger, "## PID %u ya se encuentra suspendido\n", pid);
        return 0;
    }

    t_contexto* contexto = contexto_buscar(pid);

    if(contexto == NULL)
    {
        log_info(logger, "## Error suspendiendo PID %u: contexto inexistente\n", pid);
        return -1;
    }

    int bloques_necesarios = 0;

    pthread_mutex_lock(&mutex_contextos);

    for(int i = 0; i < list_size(contexto->segmentos); i++)
    {
        t_segmento* segmento = list_get(contexto->segmentos, i);
        bloques_necesarios += (segmento->limite + swap_block_size - 1) / swap_block_size;
    }

    pthread_mutex_unlock(&mutex_contextos);

    if(contar_bloques_libres_swap() < bloques_necesarios)
    {
        log_info(logger, "## Error suspendiendo PID %u: no hay espacio suficiente en SWAP\n", pid);
        return -1;
    }

    t_proceso_suspendido* suspendido = malloc(sizeof(t_proceso_suspendido));

    if(suspendido == NULL)
    {
        return -1;
    }

    suspendido->pid = pid;
    suspendido->segmentos = list_create();

    pthread_mutex_lock(&mutex_contextos);
    int cantidad_segmentos = list_size(contexto->segmentos);
    pthread_mutex_unlock(&mutex_contextos);

    for(int i = 0; i < cantidad_segmentos; i++)
    {
        pthread_mutex_lock(&mutex_contextos);

        // Siempre el primero: a medida que liberamos memoria fisica
        // "de a 1" (mas abajo) lo sacamos de contexto->segmentos.
        t_segmento* segmento = list_get(contexto->segmentos, 0);
        uint32_t id_segmento = segmento->id;
        uint32_t base = segmento->base;
        uint32_t tamanio = segmento->limite;

        pthread_mutex_unlock(&mutex_contextos);

        t_segmento_suspendido* segmento_suspendido = malloc(sizeof(t_segmento_suspendido));
        if(segmento_suspendido == NULL) { destruir_proceso_suspendido(suspendido); return -1; }

        segmento_suspendido->id_segmento = id_segmento;
        segmento_suspendido->tamanio = tamanio;
        segmento_suspendido->bloques = list_create();
        list_add(suspendido->segmentos, segmento_suspendido);

        if(tamanio > 0)
        {
            void* datos_segmento = malloc(tamanio);
            if(datos_segmento == NULL) { destruir_proceso_suspendido(suspendido); return -1; }

            log_info(logger, "SUSPENSION: leyendo segmento %u del PID %u - base=%u tamanio=%u\n",
                   id_segmento, pid, base, tamanio);

            int resultado_lectura = leer_memoria_interna(base, tamanio, datos_segmento);
            log_info(logger, "SUSPENSION: resultado lectura segmento %u = %d\n",
                   id_segmento, resultado_lectura);

            if(resultado_lectura != 0) {
                log_info(logger, "## Error leyendo segmento %u del PID %u\n", id_segmento, pid);
                free(datos_segmento);
                destruir_proceso_suspendido(suspendido);
                return -1;
            }

            uint32_t offset = 0;
            while(offset < tamanio)
            {
                int numero_bloque = reservar_bloque_swap();
                if(numero_bloque == -1) {
                    free(datos_segmento);
                    destruir_proceso_suspendido(suspendido);
                    return -1;
                }

                uint32_t bytes_restantes = tamanio - offset;
                uint32_t bytes_validos =
                    bytes_restantes < (uint32_t)swap_block_size
                        ? bytes_restantes : (uint32_t)swap_block_size;

                void* buffer_bloque = calloc(1, swap_block_size);
                if(buffer_bloque == NULL) {
                    liberar_bloque_swap(numero_bloque);
                    free(datos_segmento);
                    destruir_proceso_suspendido(suspendido);
                    return -1;
                }

                memcpy(buffer_bloque, (char*)datos_segmento + offset, bytes_validos);
                log_info(logger, "SUSPENSION: enviando bloque %d a SWAP\n", numero_bloque);
                escribir_en_swap(numero_bloque, buffer_bloque);
                log_info(logger, "SUSPENSION: bloque %d guardado en SWAP\n", numero_bloque);
                free(buffer_bloque);

                t_bloque_swap* bloque_suspendido = malloc(sizeof(t_bloque_swap));
                if(bloque_suspendido == NULL) {
                    liberar_bloque_swap(numero_bloque);
                    free(datos_segmento);
                    destruir_proceso_suspendido(suspendido);
                    return -1;
                }
                bloque_suspendido->numero_bloque = numero_bloque;
                bloque_suspendido->bytes_validos = bytes_validos;
                list_add(segmento_suspendido->bloques, bloque_suspendido);

                offset += bytes_validos;
            }

            free(datos_segmento);
        }

        // Segmento ya integro en SWAP: liberamos SU memoria fisica ahora,
        // de a 1, como pide el enunciado ("se irán moviendo de a 1
        // segmento y se liberará la memoria una vez que el mismo se
        // encuentra copiado").
        pthread_mutex_lock(&mutex_contextos);
        pthread_mutex_lock(&mutex_huecos);

        list_remove(contexto->segmentos, 0);

        if(tamanio > 0) {
            t_hueco* nuevo_hueco = malloc(sizeof(t_hueco));
            nuevo_hueco->base = base;
            nuevo_hueco->tamanio = tamanio;
            list_add(huecos_libres, nuevo_hueco);
            consolidar_huecos_libres();
        }

        pthread_mutex_unlock(&mutex_huecos);
        pthread_mutex_unlock(&mutex_contextos);

        free(segmento);
    }
    pthread_mutex_lock(&mutex_procesos_suspendidos);
    list_add(procesos_suspendidos, suspendido);
    pthread_mutex_unlock(&mutex_procesos_suspendidos);

    log_info(logger, "## PID %u suspendido - Segmentos: %d - Bloques SWAP: %d\n",
           pid, cantidad_segmentos, bloques_necesarios);

    return 0;
}
// Dessuspender procesos del swap
int desuspender_proceso_de_swap(uint32_t pid)
{
    if(fd_swap == -1)
    {
        log_info(logger, "## Error desuspendiendo PID %u: SWAP no conectado\n", pid);
        return -1;
    }

    if(swap_block_size <= 0)
    {
        log_info(logger, "## Error desuspendiendo PID %u: SWAP no inicializado\n", pid);
        return -1;
    }

    t_proceso_suspendido* suspendido = buscar_proceso_suspendido(pid);

    if(suspendido == NULL)
    {
        log_info(logger, "## Error desuspendiendo PID %u: el proceso no esta suspendido\n", pid);
        return -1;
    }

    t_contexto* contexto = contexto_buscar(pid);

    if(contexto == NULL)
    {
        log_info(logger, "## Error desuspendiendo PID %u: contexto inexistente\n", pid);
        return -1;
    }

    /*
     * Guardamos temporalmente los segmentos que vamos restaurando.
     */
    t_list* segmentos_restaurados = list_create();

    int cantidad_segmentos = list_size(suspendido->segmentos);

    for(int i = 0; i < cantidad_segmentos; i++)
    {
        t_segmento_suspendido* segmento_suspendido =
            list_get(suspendido->segmentos, i);

        t_segmento* segmento_nuevo = malloc(sizeof(t_segmento));

        if(segmento_nuevo == NULL)
        {
            liberar_segmentos_restaurados(segmentos_restaurados);
            return -1;
        }

        uint32_t base_nueva = 0;

        if(reservar_espacio_fisico(segmento_suspendido->tamanio, &base_nueva) != 0)
        {
            log_info(logger, "## Error desuspendiendo PID %u: no hay memoria para el segmento %u\n",
                   pid, segmento_suspendido->id_segmento);

            free(segmento_nuevo);
            liberar_segmentos_restaurados(segmentos_restaurados);
            return -1;
        }

        segmento_nuevo->id = segmento_suspendido->id_segmento;
        segmento_nuevo->base = base_nueva;
        segmento_nuevo->limite = segmento_suspendido->tamanio;

        list_add(segmentos_restaurados, segmento_nuevo);

        if(segmento_suspendido->tamanio == 0)
        {
            continue;
        }

        void* datos_segmento = calloc(1, segmento_suspendido->tamanio);

        if(datos_segmento == NULL)
        {
            liberar_segmentos_restaurados(segmentos_restaurados);
            return -1;
        }

        uint32_t offset = 0;

        /*
         * Recuperamos del SWAP todos los bloques correspondientes al segmento.
         */
        for(int j = 0; j < list_size(segmento_suspendido->bloques); j++)
        {
            t_bloque_swap* bloque = list_get(segmento_suspendido->bloques, j);

            void* buffer_bloque = malloc(swap_block_size);

            if(buffer_bloque == NULL)
            {
                free(datos_segmento);
                liberar_segmentos_restaurados(segmentos_restaurados);
                return -1;
            }

            log_info(logger, "DESUSPENSION: leyendo bloque %u de SWAP\n", bloque->numero_bloque);

            leer_de_swap(bloque->numero_bloque, buffer_bloque);

            uint32_t bytes_restantes = segmento_suspendido->tamanio - offset;

            uint32_t bytes_a_copiar =
                bloque->bytes_validos < bytes_restantes
                    ? bloque->bytes_validos
                    : bytes_restantes;

            memcpy((char*)datos_segmento + offset, buffer_bloque, bytes_a_copiar);

            offset += bytes_a_copiar;

            free(buffer_bloque);

            if(offset >= segmento_suspendido->tamanio)
            {
                break;
            }
        }

        if(offset != segmento_suspendido->tamanio)
        {
            log_info(logger, "## Error desuspendiendo PID %u: faltan datos del segmento %u\n",
                   pid, segmento_suspendido->id_segmento);

            free(datos_segmento);
            liberar_segmentos_restaurados(segmentos_restaurados);
            return -1;
        }

        /*
         * Escribimos nuevamente el segmento en el Memory Stick.
         */
        int resultado_escritura =
            escribir_memoria_interna(base_nueva, segmento_suspendido->tamanio, datos_segmento);

        if(resultado_escritura != 0)
        {
            log_info(logger, "## Error restaurando segmento %u del PID %u en Memory Stick\n",
                   segmento_suspendido->id_segmento, pid);

            free(datos_segmento);
            liberar_segmentos_restaurados(segmentos_restaurados);
            return -1;
        }

        log_info(logger, "DESUSPENSION: segmento %u restaurado - base=%u tamanio=%u\n",
               segmento_suspendido->id_segmento, base_nueva, segmento_suspendido->tamanio);

        free(datos_segmento);
    }

    /*
     * Agregamos los segmentos restaurados nuevamente al contexto del proceso.
     */
    pthread_mutex_lock(&mutex_contextos);

    for(int i = 0; i < list_size(segmentos_restaurados); i++)
    {
        t_segmento* segmento = list_get(segmentos_restaurados, i);
        list_add(contexto->segmentos, segmento);
    }

    pthread_mutex_unlock(&mutex_contextos);

    /*
     * Destruimos únicamente la lista contenedora.
     * Los segmentos ahora pertenecen al contexto.
     */
    list_destroy(segmentos_restaurados);

    /*
     * Quitamos al proceso de la lista de suspendidos.
     */
    pthread_mutex_lock(&mutex_procesos_suspendidos);

    for(int i = 0; i < list_size(procesos_suspendidos); i++)
    {
        t_proceso_suspendido* actual = list_get(procesos_suspendidos, i);

        if(actual == suspendido)
        {
            list_remove(procesos_suspendidos, i);
            break;
        }
    }

    pthread_mutex_unlock(&mutex_procesos_suspendidos);

    /*
     * Libera las estructuras de suspensión y marca los bloques de SWAP como libres.
     */
    destruir_proceso_suspendido(suspendido);

    log_info(logger, "## PID %u desuspendido - Segmentos restaurados: %d\n",
           pid, cantidad_segmentos);

    return 0;
}
void solicitar_desalojo_para_compactar(uint32_t pid_solicitante)
{
    pthread_mutex_lock(&mutex_scheduler_compactacion);

    int32_t aviso = OP_INICIO_COMPACTACION;
    send(fd_scheduler_compactacion, &aviso, sizeof(int32_t), 0);
    send(fd_scheduler_compactacion, &pid_solicitante, sizeof(uint32_t), 0);

    int32_t confirmacion;
    recv(fd_scheduler_compactacion, &confirmacion, sizeof(int32_t), MSG_WAITALL);

    pthread_mutex_unlock(&mutex_scheduler_compactacion);
}
void avisar_scheduler_memoria_liberada(void)
{
    if (fd_scheduler_compactacion == -1) return; // Scheduler todavía no conectó este canal

    pthread_mutex_lock(&mutex_scheduler_compactacion);
    int32_t aviso = OP_MEMORIA_LIBERADA;
    send(fd_scheduler_compactacion, &aviso, sizeof(int32_t), 0);
    pthread_mutex_unlock(&mutex_scheduler_compactacion);
}
#define INTERVALO_CHEQUEO_STICK_MS 1000

static t_memory_stick* stick_buscado_por_puntero;

bool mismo_puntero_stick(void* elemento) {
    return (t_memory_stick*) elemento == stick_buscado_por_puntero;
}

void* vigilar_memory_stick(void* arg) {
    t_memory_stick* stick = (t_memory_stick*) arg;

    while (1) {
        usleep(INTERVALO_CHEQUEO_STICK_MS * 1000);

        pthread_mutex_lock(&mutex_memory_sticks);
        stick_buscado_por_puntero = stick;
        bool sigue_existiendo = (list_find(memory_sticks, mismo_puntero_stick) != NULL);
        pthread_mutex_unlock(&mutex_memory_sticks);

        if (!sigue_existiendo) {
            // Otro hilo (una operación de lectura/escritura activa)
            // ya detectó la caída y disparó el BSOD antes que nosotros.
            break;
        }

        char buffer_peek;
        int resultado = recv(stick->fd, &buffer_peek, 1,
                              MSG_PEEK | MSG_DONTWAIT);

        if (resultado == 0) {
            t_memory_stick copia = *stick;
            notificar_bsod_y_morir(&copia);
            break;
        }

        if (resultado < 0 && errno != EWOULDBLOCK && errno != EAGAIN) {
            t_memory_stick copia = *stick;
            notificar_bsod_y_morir(&copia);
            break;
        }
    }

    return NULL;
}

void *atender_cliente_memory(void *arg)
{
    int fd = *(int *)arg;
    free(arg);

    int32_t tipo_modulo;
    recv(fd, &tipo_modulo, sizeof(int32_t), MSG_WAITALL);

    if (tipo_modulo == MODULO_CPU) {
        log_info(logger, "## CPU %d Conectada", fd);
        log_info(logger, "## CPU Conectada - FD: %d", fd);
        int32_t ok = 0;
        send(fd, &ok, sizeof(int32_t), 0);
    }
   else if (tipo_modulo == MODULO_KERNELSCHEDULER) {
        log_info(logger, "## Kernel Scheduler Conectado - FD del socket: %d", fd);
        fd_kernel_scheduler = fd;   // ← guardar el fd
        int32_t ok = 0;
        send(fd, &ok, sizeof(int32_t), 0);
        // canal dedicado para pedirle al Scheduler que desaloje
        // las CPUs antes de compactar. El Scheduler ya debe estar
        // escuchando en PUERTO_COMPACTACION en este punto.
        fd_scheduler_compactacion = creaConex(IP_SCHEDULER, PUERTO_COMPACTACION);
        if (fd_scheduler_compactacion == -1) {
        log_error(logger, "No se pudo conectar al canal de compactación del Scheduler");
    }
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
        avisar_scheduler_memoria_liberada();
        // NUEVO: hilo vigía para detectar si este stick se desconecta
        // "en frío" (sin que haya una operación de lectura/escritura
        // en curso contra él). Ver vigilar_memory_stick().
        pthread_t hilo_vigia_stick;
        pthread_create(&hilo_vigia_stick, NULL, vigilar_memory_stick, nuevo);
        pthread_detach(hilo_vigia_stick);

        // Este fd pasa a ser un socket de USO SALIENTE: a partir de ahora
        // kernel_memory es quien manda OP_LEER_MEMORIA/OP_ESCRIBIR_MEMORIA
        // por acá (ver mover_segmento_en_memory_stick,
        // reenviar_lectura_a_memory_stick, reenviar_escritura_a_memory_stick),
        // todos protegidos por mutex_memory_sticks. Si este hilo sigue de
        // largo hacia el while(1) de abajo, quedan DOS hilos leyendo el
        // mismo socket en paralelo y las respuestas del Memory Stick se
        // reparten al azar entre ambos, corrompiendo el protocolo.
        return NULL;
    }
    else if (tipo_modulo == MODULO_SWAP) {
    fd_swap = fd;
    log_info(logger, "## SWAP Conectado - FD: %d", fd);
    int32_t ok = 0;
    send(fd, &ok, sizeof(int32_t), 0);

    // SWAP manda OP_INFO_SWAP una única vez, apenas se conecta, antes
    // de pasar a resolver pedidos de lectura/escritura. Lo leemos acá
    // mismo, sincrónicamente, y NO entramos al while(1) genérico de
    // abajo: a partir de este punto el fd es de uso SALIENTE exclusivo
    // (kernel_memory manda OP_ESCRIBIR_SWAP/OP_LEER_SWAP desde
    // escribir_en_swap/leer_de_swap, protegido por mutex_socket_swap).
    int32_t operacion_info;
    recv(fd, &operacion_info, sizeof(int32_t), MSG_WAITALL);

    if (operacion_info == OP_INFO_SWAP) {
        recv(fd, &swap_block_size, sizeof(int), MSG_WAITALL);
        recv(fd, &swap_total_size, sizeof(int), MSG_WAITALL);

        cantidad_bloques_swap = swap_total_size / swap_block_size;

        free(bloques_swap_ocupados);
        bloques_swap_ocupados = calloc(cantidad_bloques_swap, sizeof(bool));

        log_info(logger, "## Info SWAP recibida - BLOCK_SIZE=%d, SWAP_SIZE=%d, BLOQUES=%d\n",
               swap_block_size, swap_total_size, cantidad_bloques_swap);
    } else {
        log_error(logger, "Se esperaba OP_INFO_SWAP y se recibio %d", operacion_info);
    }

    return NULL;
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
            log_info(logger, "## PID: %u - Obtener instrucción: %u - Instrucción: %s\n", pid, pc, respuesta);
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
            log_info(logger, "## Espacio libre solicitado - Respondiendo: %u bytes\n", espacio_libre);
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
        log_info(logger, "MEMORY: ENTRE A OP_CREAR_PROCESO\n");

        uint32_t pid;
        recv(fd, &pid, sizeof(uint32_t), MSG_WAITALL);

        char path[256];
        recv(fd, path, 256, MSG_WAITALL);

        path[255] = '\0';

        log_info(logger, "MEMORY: pid=%u path=%s\n", pid, path);


        t_contexto *ctx = contexto_crear(pid, path);

        cargar_programa_en_memoria(pid, path);


        pthread_mutex_lock(&mutex_contextos);
        list_add(contextos, ctx);
        pthread_mutex_unlock(&mutex_contextos);

            
        log_info(logger, "## PID: %u - Proceso Creado", pid);


        // NUEVO
        int32_t evento = OP_CREAR_PROCESO;
        int32_t resultado = 0;
        send(fd, &resultado, sizeof(int32_t), 0);

        log_info(logger, "MEMORY: OK enviado al Scheduler\n");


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
                pthread_mutex_lock(&mutex_compactacion_global);

                // Re-chequear: mientras esperabamos el lock, otro hilo
                // pudo haber compactado y liberado espacio suficiente.
                pthread_mutex_lock(&mutex_huecos);
                hay_espacio = hay_espacio_contiguo(tamanio);
                pthread_mutex_unlock(&mutex_huecos);

                if (!hay_espacio)
                {
                    solicitar_desalojo_para_compactar(pid);
                    compactar_memoria();
                }

                pthread_mutex_unlock(&mutex_compactacion_global);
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

            log_info(logger, "## PID: %u - Segmento Creado %u - Tamaño: %u\n", pid, id_segmento, tamanio);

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
            log_info(logger, "MEMORY: ENTRE A OP_OBTENER_CONTEXTO\n");

            uint32_t pid;
            recv(fd, &pid, sizeof(uint32_t), MSG_WAITALL);

            log_debug(logger, "PID solicitado = %u", pid);

            t_contexto *ctx = contexto_buscar(pid);

            if(ctx == NULL){
                log_info(logger, "MEMORY: CONTEXTO NO ENCONTRADO\n");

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

            log_info(logger, "MEMORY: Contexto actualizado. PC=%u\n", ctx->PC);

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

            log_info(logger, "MEMORY: Hueco liberado base=%u tamaño=%u\n", hueco->base, hueco->tamanio);
            
            list_add(huecos_libres, hueco);

            fusionar_huecos();

            // Si después implementás fusionar_huecos(), llamala acá.
            // fusionar_huecos();

            pthread_mutex_unlock(&mutex_huecos);

            log_info(logger, "## PID: %u - Segmento Eliminado %u\n",
                pid, id_segmento);

            free(seg);

            int32_t ok = 0;
            send(fd, &ok, sizeof(int32_t), 0);
            avisar_scheduler_memoria_liberada();
            break;
        }

        case OP_INFO_SWAP:
        {
        recv(fd, &swap_block_size, sizeof(int), MSG_WAITALL);
        recv(fd, &swap_total_size, sizeof(int), MSG_WAITALL);

        cantidad_bloques_swap = swap_total_size / swap_block_size;

        free(bloques_swap_ocupados);
        bloques_swap_ocupados = calloc(cantidad_bloques_swap, sizeof(bool));

        log_info(logger, "## Info SWAP recibida - BLOCK_SIZE=%d, SWAP_SIZE=%d, BLOQUES=%d\n",
            swap_block_size, swap_total_size, cantidad_bloques_swap);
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

                log_info(logger, "Le dimos todos los sticks a la golosa del CPU\n");

                break;
             }

        case OP_SUSPENDER_PROCESO: {
            uint32_t pid;
            recv(fd, &pid, sizeof(uint32_t), MSG_WAITALL);

            int32_t resultado = suspender_proceso_en_swap(pid);

            int32_t evento = OP_SUSPENDER_PROCESO;
            
            send(fd, &resultado, sizeof(int32_t), 0);
            break;
        }   

        case OP_DESSUSPENDER_PROCESO: {
            uint32_t pid;
            recv(fd, &pid, sizeof(uint32_t), MSG_WAITALL);

            int32_t resultado = desuspender_proceso_de_swap(pid);

            int32_t evento = OP_DESSUSPENDER_PROCESO;
            
            send(fd, &resultado, sizeof(int32_t), 0);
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

            log_info(logger, "## PID: %u - Proceso Finalizado\n", pid);

            int32_t ok = 0;
            send(fd, &ok, sizeof(int32_t), 0);
            break;
        }

        default:
            log_info(logger, "## Operacion desconocida recibida: %d\n", operacion);
            break;
        }
    }

    close(fd);
    return NULL;
}
pthread_mutex_t mutex_bsod = PTHREAD_MUTEX_INITIALIZER;
int bsod_en_curso = 0;

// Se llama la PRIMERA vez que un recv()/send() contra un Memory Stick
// indica que el socket se cayó. Notifica al Scheduler y termina este
// proceso: si la memoria está corrupta, Kernel Memory tampoco puede
// seguir operando.
void notificar_bsod_y_morir(t_memory_stick* stick) {

    pthread_mutex_lock(&mutex_bsod);
    if (bsod_en_curso) {
        // Otro hilo ya está en este camino (p.ej. dos operaciones
        // concurrentes pegaron contra el mismo stick caído). Dejamos
        // que sea el primero el que termine el proceso.
        pthread_mutex_unlock(&mutex_bsod);
        while (1) pause();
    }
    bsod_en_curso = 1;
    pthread_mutex_unlock(&mutex_bsod);

    log_error(logger,
        "## Memory Stick desconectado (base=%u tamanio=%u) - Memoria corrupta",
        stick ? stick->base : 0, stick ? stick->tamanio : 0);

    if (fd_scheduler_compactacion != -1) {
        int32_t aviso = OP_BSOD;
        send(fd_scheduler_compactacion, &aviso, sizeof(int32_t), 0);
    }

    log_error(logger, "## Blue Screen of Death - Kernel Memory finalizando");
    log_info(logger, "*** BSOD: Memory Stick desconectado. Kernel Memory finalizando. ***\n");

    log_destroy(logger);
    exit(EXIT_FAILURE);
}

//---------------------------//
// -------- MAIN ----------- //
//---------------------------//

int main(int argc, char *argv[])
{   
    signal(SIGPIPE, SIG_IGN);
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


    // Mutex
    pthread_mutex_init(&mutex_contextos, NULL);
    pthread_mutex_init(&mutex_programas, NULL);
    pthread_mutex_init(&mutex_memory_sticks, NULL);
    pthread_mutex_init(&mutex_huecos, NULL);
    pthread_mutex_init(&mutex_compactacion_global, NULL); 
    procesos_suspendidos = list_create();
    pthread_mutex_init(&mutex_bloques_swap, NULL);
    pthread_mutex_init(&mutex_procesos_suspendidos, NULL);
    pthread_mutex_init(&mutex_socket_swap, NULL);


    // Servidor Kernel Memory
    int fd_escucha = inicServ("4444");

    if (fd_escucha == -1)
    {
        log_info(logger, "Error iniciando servidor\n");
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