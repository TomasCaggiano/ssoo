#ifndef CONNECT_H_
#define CONNECT_H_
#include<netdb.h>
#include <stdint.h>
typedef enum {
    MODULO_KERNELSCHEDULER = 1,
    MODULO_CPU,
    MODULO_MEMORIASTICK,
    MODULO_SWAP,
    MODULO_IO
}t_modulo;

#define IP_SCHEDULER "127.0.0.1"
#define IP_MEMORY    "127.0.0.1"
#define IP_SWAP      "127.0.0.1"
#define IP_IO        "127.0.0.1"
#define IP_STICK     "127.0.0.1"
#define IP_CPU       "127.0.0.1"
typedef enum {
    OP_FETCH = 1,
    OP_ESPACIO_LIBRE = 2,  
    OP_CREAR_PROCESO = 3,  
    OP_LEER_MEMORIA = 4,
    OP_ESCRIBIR_MEMORIA = 5,
    OP_CREAR_SEGMENTO = 6,
    OP_OBTENER_CONTEXTO = 7,
    OP_GUARDAR_CONTEXTO = 8,
    OP_ELIMINAR_SEGMENTO = 9,
    OP_INFO_SWAP = 10,
    OP_LEER_SWAP = 11,
    OP_ESCRIBIR_SWAP = 12,
    OP_OBTENER_MEMORY_STICKS = 13,
    OP_SUSPENDER_PROCESO = 14,
    OP_DESSUSPENDER_PROCESO = 15,
    OP_FINALIZAR_PROCESO = 16,
    OP_MUTEX_CREATE = 17,
    OP_MUTEX_LOCK   = 18,
    OP_MUTEX_UNLOCK = 19,
    OP_INIT_PROC    = 20,
    OP_INICIO_COMPACTACION = 21,  
    OP_FIN_COMPACTACION    = 22,
    OP_BSOD                = 23,
    OP_MEMORIA_LIBERADA    = 24
} t_operacion;


int creaConex(char* ip, char* puerto);
int inicServ(char* puerto);
void handC(int fd_conexion, int32_t modulo);
void handS(int fd_escucha);
#endif