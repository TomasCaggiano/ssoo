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

typedef enum {
    OP_FETCH = 1,
    OP_ESPACIO_LIBRE,
    OP_CREAR_PROCESO,
    OP_LEER_MEMORIA,
    OP_ESCRIBIR_MEMORIA,

    OP_INFO_SWAP,
    OP_LEER_SWAP,
    OP_ESCRIBIR_SWAP

} t_operacion;


int creaConex(char* ip, char* puerto);
int inicServ(char* puerto);
void handC(int fd_conexion, int32_t modulo);
void handS(int fd_escucha);
#endif