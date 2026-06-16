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

#define MAX_LINE  128

// CheckPoint 3 
typedef struct {
    uint32_t id;
    uint32_t base;
    uint32_t limite;
} t_segmento;

typedef struct {
    uint32_t base;
    uint32_t tamanio;
} t_hueco;

typedef struct {
    uint32_t pid;

    // Registros de la CPU
    uint32_t PC;
    uint8_t  AX, BX, CX, DX;
    uint32_t EAX, EBX, ECX, EDX;
    uint32_t SI, DI;

    char* path;

    // Tabla de segmentos
    t_list* segmentos;

} t_contexto;

// VARIABLES GLOBALES
t_list* contextos;
pthread_mutex_t mutex_contextos;

t_list* huecos_libres;
pthread_mutex_t mutex_huecos;

char* algoritmo_asignacion = "BEST"; // o "WORST"

/* 
Dado el path de un archivo de instrucciones y un numero de linea (PC),
lee el archivo linea por linea hasta llegar a la linea que corresponde
al PC (Program Counter) y la guarda en el buffer. Si el PC esta fuera de rango devuelve "EXIT" 
*/

int obtener_instruccion(const char* path, uint32_t pc, char* buffer) {
    FILE* archivo = fopen(path, "r");
    if (archivo == NULL) {
        printf("Error abriendo archivo: %s\n", path);
        return -1;
    }

    char linea[MAX_LINE];
    uint32_t linea_actual = 0;

    while (fgets(linea, MAX_LINE, archivo)) {
        linea[strcspn(linea, "\n")] = '\0'; // strcspn es una función de C que busca la primera 
        //ocurrencia de un caracter dentro de un string y te devuelve la posición donde lo encontró
        if (linea_actual == pc) {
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

t_contexto* contexto_crear(uint32_t pid, char* path) {
    t_contexto* ctx = malloc(sizeof(t_contexto));

    ctx->pid = pid;
    ctx->path = strdup(path);

    // Registros todos en 0
    ctx->PC = 0;
    ctx->AX = 0; ctx->BX = 0; ctx->CX = 0; ctx->DX = 0;
    ctx->EAX = 0; ctx->EBX = 0; ctx->ECX = 0; ctx->EDX = 0;
    ctx->SI = 0; ctx->DI = 0;

    // Tabla de segmentos vacía
    ctx->segmentos = list_create();

    return ctx;
}


/* Busca y devuelve el contexto de ejecucion de un proceso dado su PID.
   Usa una variable global auxiliar (ctx_pid_buscado) porque list_find
   solo acepta funciones de comparacion con un unico parametro.
   Devuelve NULL si no encuentra el contexto. */
   
static uint32_t ctx_pid_buscado;

bool mismo_pid_contexto(void* elemento) {
    t_contexto* ctx = (t_contexto*) elemento;
    return ctx->pid == ctx_pid_buscado;
}

t_contexto* contexto_buscar(uint32_t pid) {
    ctx_pid_buscado = pid;
    return list_find(contextos, mismo_pid_contexto);
}

t_hueco* best_fit(uint32_t tamanio) {
    t_hueco* mejor = NULL;
    for (int i = 0; i < list_size(huecos_libres); i++) {
        t_hueco* hueco = list_get(huecos_libres, i);
        if (hueco->tamanio >= tamanio && (mejor == NULL || hueco->tamanio < mejor->tamanio)) {
            mejor = hueco;
        }
    }
    return mejor;
}

t_hueco* worst_fit(uint32_t tamanio) {
    t_hueco* mejor = NULL;
    for (int i = 0; i < list_size(huecos_libres); i++) {
        t_hueco* hueco = list_get(huecos_libres, i);
        if (hueco->tamanio >= tamanio && (mejor == NULL || hueco->tamanio > mejor->tamanio)) {
            mejor = hueco;
        }
    }
    return mejor;
}

t_hueco* seleccionar_hueco(uint32_t tamanio) {
    if (strcmp(algoritmo_asignacion, "BEST") == 0) {
        return best_fit(tamanio);
    } else {
        return worst_fit(tamanio);
    }
}

// El Kernel Memory tiene que recibir el PID y el PC, y mandar la instrucción.

/* Esta funcion se ejecuta en un hilo separado por cada cliente que se conecta.
Puede atender tanto a la CPU como al Scheduler.
Primero hace el handshake para saber que modulo se conecto,
y despues entra en un loop recibiendo mensajes y respondiendo segun el tipo.*/

void* atender_cliente_memory(void* arg) {

    /* Recuperamos el file descriptor del cliente.
    Lo casteamos de void* a int* y lo desreferenciamos para obtener el valor.
    Liberamos la memoria porque fue reservada con malloc en el loop principal. */

    int fd = *(int*)arg;
    free(arg);

    // Handshake: recibimos que modulo se conecto
    // y le respondemos OK para confirmar la conexion.
    int32_t tipo_modulo;
    recv(fd, &tipo_modulo, sizeof(int32_t), MSG_WAITALL);

    if (tipo_modulo == MODULO_CPU) {
        printf("## CPU Conectada - FD: %d\n", fd);
    } else if (tipo_modulo == MODULO_KERNELSCHEDULER) {
        printf("## Kernel Scheduler Conectado - FD del socket: %d\n", fd);
    }

    // Respondemos OK para confirmar la conexion
    int32_t ok = 0;
    send(fd, &ok, sizeof(int32_t), 0);

    // Loop principal: nos quedamos esperando mensajes del cliente.
    // Cada mensaje empieza con un codigo de operacion que nos dice que tipo es.
    while (1) {

        // Recibimos el codigo de operacion.
        // Si recv devuelve 0 o negativo el cliente se desconecto, salimos.
        int32_t operacion;
        int r = recv(fd, &operacion, sizeof(int32_t), MSG_WAITALL);
        if (r <= 0) break;

        switch (operacion) {

            
            /* La CPU pide una instruccion.
            Recibe PID y PC, busca la instruccion en el archivo
            y se la devuelve a la CPU.*/
            
        case OP_FETCH: {
            uint32_t pid, pc;
            recv(fd, &pid, sizeof(uint32_t), MSG_WAITALL);
            recv(fd, &pc, sizeof(uint32_t), MSG_WAITALL);

            char respuesta[MAX_LINE];
            memset(respuesta, 0, MAX_LINE);

            t_contexto* ctx = contexto_buscar(pid);

            if (ctx == NULL) {
                strncpy(respuesta, "EXIT", MAX_LINE);
            } else {
                obtener_instruccion(ctx->path, pc, respuesta);
            }

            printf("## PID: %u - Obtener instrucción: %u - Instrucción: %s\n", pid, pc, respuesta);
            send(fd, respuesta, MAX_LINE, 0);
            break;
            }

            /* El Scheduler pregunta cuanto espacio libre hay.
            Por ahora devolvemos un valor fijo (mock).
            Cuando implementemos la memoria real esto cambia.*/
            case OP_ESPACIO_LIBRE: {
                uint32_t espacio_libre = 1024;
                send(fd, &espacio_libre, sizeof(uint32_t), 0);

                printf("## Espacio libre solicitado - Respondiendo: %u bytes\n", espacio_libre);
                break;
            }

            // El Scheduler avisa que creo un proceso nuevo.
            // Recibimos el PID y el path del archivo y los agregamos a la tabla.
            case OP_CREAR_PROCESO: {
            uint32_t pid;
            recv(fd, &pid, sizeof(uint32_t), MSG_WAITALL);

            char path[256];
            recv(fd, path, 256, MSG_WAITALL);

            // ctx es simplemente una variable que guarda la dirección de memoria del contexto que 
            //cree con malloc dentro de contexto_crear.
            t_contexto* ctx = contexto_crear(pid, path);

            pthread_mutex_lock(&mutex_contextos);
            list_add(contextos, ctx);
            pthread_mutex_unlock(&mutex_contextos);

            printf("## PID: %u - Proceso Creado\n", pid);
            break;
            }

            // La CPU quiere leer datos de memoria.
            // Por ahora solo respondemos OK sin implementar la lectura real.
            case OP_LEER_MEMORIA: {
                uint32_t pid, direccion, tamanio;
                recv(fd, &pid, sizeof(uint32_t), MSG_WAITALL);
                recv(fd, &direccion, sizeof(uint32_t), MSG_WAITALL);
                recv(fd, &tamanio, sizeof(uint32_t), MSG_WAITALL);

                int32_t ok = 0;
                send(fd, &ok, sizeof(int32_t), 0);

                printf("## PID: %u - Lectura - Dir. Logica: %u - Tamaño: %u\n", pid, direccion, tamanio);
                break;
            }

            // La CPU quiere escribir datos en memoria.
            // Por ahora solo respondemos OK sin implementar la escritura real.
            case OP_ESCRIBIR_MEMORIA: {
                uint32_t pid, direccion, tamanio;
                recv(fd, &pid, sizeof(uint32_t), MSG_WAITALL);
                recv(fd, &direccion, sizeof(uint32_t), MSG_WAITALL);
                recv(fd, &tamanio, sizeof(uint32_t), MSG_WAITALL);

                int32_t ok = 0;
                send(fd, &ok, sizeof(int32_t), 0);

                printf("## PID: %u - Escritura - Dir. Logica: %u - Tamaño: %u\n", pid, direccion, tamanio);
                break;
            }

            case OP_CREAR_SEGMENTO: {
                uint32_t pid, id_segmento, tamanio;
                recv(fd, &pid, sizeof(uint32_t), MSG_WAITALL);
                recv(fd, &id_segmento, sizeof(uint32_t), MSG_WAITALL);
                recv(fd, &tamanio, sizeof(uint32_t), MSG_WAITALL);

                t_contexto* ctx = contexto_buscar(pid);
                if(ctx == NULL){
                    int32_t error = -1;
                    send(fd, &error, sizeof(int32_t), 0);
                    break;
                }

                // El enunciado dice que en ese caso hay que disparar la compactación. 
                // Pero eso lo dejamos para después porque es complejo.
                t_hueco* hueco = seleccionar_hueco(tamanio);
                if (hueco == NULL ){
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
        }
    }

    // Cuando el cliente se desconecta cerramos el socket
    close(fd);
    return NULL;
}

//---------------------------//
// -------- MAIN ----------- //
//---------------------------//

int main(int argc, char* argv[]) {
    saludar("kernel_memory");

    contextos = list_create();
    pthread_mutex_init(&mutex_contextos, NULL);

    huecos_libres = list_create();
    pthread_mutex_init(&mutex_huecos, NULL);

    t_hueco* hueco_inicial = malloc(sizeof(t_hueco));
    hueco_inicial->base = 0;
    hueco_inicial->tamanio = 1024;
    list_add(huecos_libres, hueco_inicial);

    //Contextos hardcodeados para testing 
    t_contexto* ctx0 = contexto_crear(0, "proceso0.psc");
    t_contexto* ctx1 = contexto_crear(1, "proceso0.psc");
    t_contexto* ctx2 = contexto_crear(2, "proceso0.psc");
    list_add(contextos, ctx0);
    list_add(contextos, ctx1);
    list_add(contextos, ctx2);

    // Iniciamos el servidor en el puerto 4444
    int fd_escucha = inicServ("4444");
    if (fd_escucha == -1) {
        printf("Error iniciando servidor\n");
        return 1;
    }

    // Loop principal: acepta conexiones y crea un hilo por cada una
    while (1) {
        int* fd_cliente = malloc(sizeof(int));
        *fd_cliente = accept(fd_escucha, NULL, NULL);

        if (*fd_cliente == -1) {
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



