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

// Forward declaration: memory_stick_conectado se define mas abajo (cerca
// del resto de las funciones de comunicacion con el Memory Stick), pero
// mover_segmento_en_memory_stick (usada por compactar_memoria, que esta
// definida antes en el archivo) la necesita. Se declara aca para que
// compile sin tener que reordenar todo el archivo.
int memory_stick_conectado(void);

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

/* Libera toda la memoria asociada a un contexto: path, segmentos y el
   contexto en si. Antes no existia ninguna funcion equivalente y los
   contextos nunca se liberaban (leak). */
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
        // Antes: se hacia return dejando 'prog' (y su lista vacia) leakeado.
        // Ahora liberamos todo lo que ya se alloco antes de salir.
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

/* Busca y devuelve el contexto de ejecucion de un proceso dado su PID.

   NOTA sobre la implementacion anterior: usaba una variable global
   auxiliar (ctx_pid_buscado) para poder usar list_find (que solo acepta
   funciones de comparacion de 1 parametro). Eso funciona porque el lock
   de mutex_contextos se toma ANTES de tocar la variable global y se
   libera DESPUES de terminar de usarla, asi que no hay race condition
   real siempre y cuando nadie mas use ctx_pid_buscado en otro lado.
   Se deja documentado por las dudas se agregue otro uso de esa variable
   en el futuro y se rompa la invariante. */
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

/* Lee 'tamanio' bytes desde 'base_vieja' en el Memory Stick y los
   escribe en 'base_nueva', usando el mismo protocolo OP_LEER_MEMORIA /
   OP_ESCRIBIR_MEMORIA que ya usan reenviar_lectura_a_memory_stick y
   reenviar_escritura_a_memory_stick. Devuelve true si la migracion fue
   exitosa, false si el Memory Stick no esta conectado o algun paso
   fallo (en cuyo caso NO se debe pisar seg->base, para no dejar la
   tabla logica inconsistente con los datos fisicos).

   IMPORTANTE: a diferencia de reenviar_lectura_a_memory_stick (que
   reenvia el estado/datos directamente al cliente original), aca el
   Kernel Memory es quien actua de "cliente" frente al Memory Stick:
   le pide una lectura, guarda el resultado en un buffer propio, y
   despues le pide una escritura con esos mismos bytes en la base
   nueva. Todo esto pasa por fd_memory_stick, que es el socket que el
   Memory Stick abrio hacia nosotros en el handshake inicial
   (MODULO_MEMORIASTICK). */
bool mover_segmento_en_memory_stick(uint32_t base_vieja, uint32_t base_nueva, uint32_t tamanio)
{
    if (tamanio == 0)
        return true; // nada que mover

    if (base_vieja == base_nueva)
        return true; // ya esta en su lugar, no hace falta tocar el stick

    if (!memory_stick_conectado())
        return false;

    void *buffer = malloc(tamanio);
    if (buffer == NULL)
        return false;

    int32_t operacion;
    int32_t estado;

    pthread_mutex_lock(&mutex_memory_stick);

    // 1) Pedimos lectura de 'tamanio' bytes desde la base vieja.
    operacion = OP_LEER_MEMORIA;
    send(fd_memory_stick, &operacion, sizeof(int32_t), 0);
    send(fd_memory_stick, &base_vieja, sizeof(uint32_t), 0);
    send(fd_memory_stick, &tamanio, sizeof(uint32_t), 0);
    recv(fd_memory_stick, &estado, sizeof(int32_t), MSG_WAITALL);

    if (estado != 0)
    {
        pthread_mutex_unlock(&mutex_memory_stick);
        free(buffer);
        return false;
    }

    recv(fd_memory_stick, buffer, tamanio, MSG_WAITALL);

    // 2) Escribimos esos mismos bytes en la base nueva.
    operacion = OP_ESCRIBIR_MEMORIA;
    send(fd_memory_stick, &operacion, sizeof(int32_t), 0);
    send(fd_memory_stick, &base_nueva, sizeof(uint32_t), 0);
    send(fd_memory_stick, &tamanio, sizeof(uint32_t), 0);
    send(fd_memory_stick, buffer, tamanio, 0);
    recv(fd_memory_stick, &estado, sizeof(int32_t), MSG_WAITALL);

    pthread_mutex_unlock(&mutex_memory_stick);
    free(buffer);

    return estado == 0;
}

/* Compacta la memoria: recorre todos los segmentos de todos los
   procesos y los reacomoda de forma contigua a partir de la base 0,
   moviendo tambien los datos fisicos en el Memory Stick (no solo la
   tabla logica) para que ambas cosas queden consistentes.

   Si en algun momento falla la migracion fisica de un segmento
   (por ejemplo porque el Memory Stick se desconecto a mitad de la
   compactacion), se aborta el proceso completo SIN tocar mas nada:
   ya migramos algunos segmentos a sus bases nuevas, asi que seguir
   reordenando el resto sobre una base inconsistente seria peor que
   frenar. Se loguea el error para que se note. */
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

    if (nueva_base < tam_max_segmento)
    {
        t_hueco *h = malloc(sizeof(t_hueco));
        h->base = nueva_base;
        h->tamanio = tam_max_segmento - nueva_base;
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

// El Kernel Memory tiene que recibir el PID y el PC, y mandar la instrucción.

/* Esta funcion se ejecuta en un hilo separado por cada cliente que se conecta.
Puede atender tanto a la CPU como al Scheduler.
Primero hace el handshake para saber que modulo se conecto,
y despues entra en un loop recibiendo mensajes y respondiendo segun el tipo.*/

int memory_stick_conectado(void)
{
    return fd_memory_stick != -1;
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

void enviar_contexto(int fd, t_contexto *ctx)
{
    // Registros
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

    // Tabla de segmentos
    uint32_t cantidad = list_size(ctx->segmentos);
    send(fd, &cantidad, sizeof(uint32_t), 0);
    send(fd, &tam_max_segmento, sizeof(uint32_t), 0);

    for (int i = 0; i < cantidad; i++)
    {
        t_segmento *seg = list_get(ctx->segmentos, i);
        send(fd, &seg->id, sizeof(uint32_t), 0);
        send(fd, &seg->base, sizeof(uint32_t), 0);
        send(fd, &seg->limite, sizeof(uint32_t), 0);
    }
}

void recibir_contexto(int fd, t_contexto *ctx)
{
    // Registros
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

    // Tabla de segmentos
    uint32_t cantidad;
    recv(fd, &cantidad, sizeof(uint32_t), MSG_WAITALL);

    // Limpiamos la lista vieja
    list_clean_and_destroy_elements(ctx->segmentos, free);

    for (int i = 0; i < cantidad; i++)
    {
        t_segmento *seg = malloc(sizeof(t_segmento));
        recv(fd, &seg->id, sizeof(uint32_t), MSG_WAITALL);
        recv(fd, &seg->base, sizeof(uint32_t), MSG_WAITALL);
        recv(fd, &seg->limite, sizeof(uint32_t), MSG_WAITALL);
        list_add(ctx->segmentos, seg);
    }
}

t_hueco *seleccionar_hueco(uint32_t tamanio)
{
    if (strcmp(algoritmo_asignacion, "BEST") == 0)
        return best_fit(tamanio);
    else
        return worst_fit(tamanio);
}

void *atender_cliente_memory(void *arg)
{
    /* Recuperamos el file descriptor del cliente.
    Lo casteamos de void* a int* y lo desreferenciamos para obtener el valor.
    Liberamos la memoria porque fue reservada con malloc en el loop principal. */

    int fd = *(int *)arg;
    free(arg);

    // Handshake: recibimos que modulo se conecto
    int32_t tipo_modulo;
    recv(fd, &tipo_modulo, sizeof(int32_t), MSG_WAITALL);

    if (tipo_modulo == MODULO_CPU)
    {
        printf("## CPU Conectada - FD: %d\n", fd);
    }
    else if (tipo_modulo == MODULO_KERNELSCHEDULER)
    {
        printf("## Kernel Scheduler Conectado - FD del socket: %d\n", fd);
    }
    else if (tipo_modulo == MODULO_MEMORIASTICK)
    {
        pthread_mutex_lock(&mutex_memory_stick);
        fd_memory_stick = fd;
        pthread_mutex_unlock(&mutex_memory_stick);
    }

    // Respondemos OK para confirmar la conexion
    // (antes esto se hacia DOS veces -una aca y otra mas abajo-, lo cual
    // manda un OK de mas al cliente y desincroniza el protocolo si el
    // otro lado solo espera un OK. Se deja un solo envio.)
    int32_t resultado_ok = 0;
    send(fd, &resultado_ok, sizeof(int32_t), 0);

    // Si es el Memory Stick, despues del OK leemos su tamanio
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
                strncpy(respuesta, "EXIT", MAX_LINE - 1);
            }
            else
            {
                // obtener_instruccion SIEMPRE devuelve memoria con strdup
                // (incluso para "EXIT"), asi que siempre hay que liberarla.
                char *instr = obtener_instruccion(pid, pc);
                strncpy(respuesta, instr, MAX_LINE - 1);
                free(instr);
            }

            printf("## PID: %u - Obtener instrucción: %u - Instrucción: %s\n", pid, pc, respuesta);
            send(fd, respuesta, MAX_LINE, 0);
            break;
        }

        /* El Scheduler pregunta cuanto espacio libre hay. */
        case OP_ESPACIO_LIBRE:
        {
            uint32_t espacio_libre = 0;

            pthread_mutex_lock(&mutex_huecos);
            // Sumamos el tamanio de todos los huecos libres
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
        case OP_CREAR_PROCESO:
        {
            uint32_t pid;
            recv(fd, &pid, sizeof(uint32_t), MSG_WAITALL);

            char path[256];
            recv(fd, path, 256, MSG_WAITALL);
            path[255] = '\0'; // por seguridad, garantizamos terminador

            t_contexto *ctx = contexto_crear(pid, path);
            cargar_programa_en_memoria(pid, path);

            pthread_mutex_lock(&mutex_contextos);
            list_add(contextos, ctx);
            pthread_mutex_unlock(&mutex_contextos);

            printf("## PID: %u - Proceso Creado\n", pid);
            break;
        }

        // La CPU quiere leer datos de memoria.
        case OP_LEER_MEMORIA:
        {
            reenviar_lectura_a_memory_stick(fd);
            break;
        }

        // La CPU quiere escribir datos en memoria.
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

            // Antes este bloque de actualizar el hueco estaba duplicado
            // (copiado y pegado dos veces seguidas). La segunda vez
            // operaba sobre un puntero ya potencialmente liberado por la
            // primera (use-after-free) y, si no, restaba 'tamanio' dos
            // veces de hueco->tamanio, corrompiendo la contabilidad de
            // memoria libre. Se deja una sola vez.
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

            t_contexto *ctx = contexto_buscar(pid);

            if (ctx == NULL)
            {
                int32_t error = -1;
                send(fd, &error, sizeof(int32_t), 0);
                break;
            }

            int32_t ok = 0;
            send(fd, &ok, sizeof(int32_t), 0);

            enviar_contexto(fd, ctx);
            break;
        }

        case OP_GUARDAR_CONTEXTO:
        {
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
            break;
        }

        default:
            printf("## Operacion desconocida recibida: %d\n", operacion);
            break;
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
    programas = list_create();
    pthread_mutex_init(&mutex_programas, NULL);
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