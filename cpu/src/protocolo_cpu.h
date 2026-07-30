#ifndef PROTOCOLO_CPU_H
#define PROTOCOLO_CPU_H

#include <stdint.h>

/*
 * Protocolo unificado de retorno CPU -> Scheduler.
 *
 * Antes habia dos caminos distintos en el mismo socket (fd_cpu):
 *   - devolver_pid_al_scheduler() mandaba un uint32_t pid pelado
 *     (para EXIT, IO, MEM_ALLOC, MEM_FREE)
 *   - los casos de error mandaban un t_cpu_return completo
 *     {pid, motivo}
 * El lado Scheduler (escuchar_cpu) siempre leia sizeof(uint32_t),
 * asi que cualquier envio del segundo tipo desincronizaba el socket
 * para siempre (quedaban 4 bytes de "motivo" pegados al pid del
 * siguiente mensaje).
 *
 * Ahora TODO retorno de la CPU por fd_cpu es un t_cpu_return, sin
 * excepciones. El Scheduler usa "motivo" para decidir si el proceso
 * va a EXIT, BLOCK (por IO), o si hay que tramitar una creacion/
 * liberacion de segmento antes de decidir.
 */

typedef enum {
    MOTIVO_EXIT = 0,          // EXIT del programa: pasar a EXIT_STATE
    MOTIVO_BLOCK_IO,           // syscall STDIN/STDOUT/SLEEP: pasar a BLOCK
    MOTIVO_MEM_ALLOC,          // MEM_ALLOC ya resuelto por la CPU contra Kernel Memory: vuelve a READY
    MOTIVO_MEM_FREE,           // MEM_FREE ya resuelto por la CPU contra Kernel Memory: vuelve a READY
    MOTIVO_INTERRUPTED,        // la CPU fue interrumpida (desalojo / fin de quantum): vuelve a READY
    MOTIVO_ERROR_CONTEXTO,     // no se pudo pedir el contexto a Kernel Memory
    MOTIVO_ERROR_FETCH,         // no se pudo hacer fetch de instruccion
    MOTIVO_MUTEX_CREATE,   // ← nuevo
    MOTIVO_MUTEX_LOCK,     // ← nuevo
    MOTIVO_MUTEX_UNLOCK,   // ← nuevo
    MOTIVO_INIT_PROC,     // ← nuevo
    MOTIVO_SEG_FAULT,
    MOTIVO_COMPACTACION    
} t_motivo_retorno;

// Paquete extra que la CPU manda después de MOTIVO_MUTEX_*
typedef struct {
    char nombre[32];
} t_solicitud_mutex;

// Paquete extra que la CPU manda después de MOTIVO_INIT_PROC
typedef struct {
    char path[256];
    int  prioridad;
} t_solicitud_init_proc;

typedef struct {
    uint32_t pid;
    uint32_t motivo; // t_motivo_retorno
} t_cpu_return;

// Para distinguir, dentro de BLOCK_IO, que tipo de IO pidio el proceso.
// Se manda como un campo extra SOLO cuando motivo == MOTIVO_BLOCK_IO.
typedef enum {
    IO_TIPO_STDIN = 0,
    IO_TIPO_STDOUT,
    IO_TIPO_SLEEP
} t_io_tipo;

// Paquete adicional que la CPU manda SIEMPRE que motivo == MOTIVO_BLOCK_IO,
// inmediatamente despues del t_cpu_return. Lleva todo lo que el Scheduler
// necesita reenviarle al modulo IO correspondiente sin tener que volver a
// consultar a nadie:
//
//   - tipo: que IO atiende esto (STDIN/STDOUT/SLEEP)
//   - parametro_numerico: para STDIN es la "cantidad" de bytes a leer
//     (viene de op2 de la instruccion STDIN), para SLEEP son los
//     "milisegundos" a dormir (op1 de la instruccion SLEEP). No se usa
//     para STDOUT.
//   - tamanio_datos: SOLO para STDOUT, cuantos bytes hay en el buffer
//     que sigue a continuacion de este struct (el buffer en si se manda
//     aparte, con un send() de tamanio_datos bytes).
//
// Los atender_* de cada modulo IO (stdin_io.c, stdout_io.c, sleep_io.c)
// ya esperaban este contrato (pid + un segundo entero, o pid + size +
// buffer para STDOUT); antes el Scheduler no se lo mandaba porque la
// CPU no se lo pasaba a el.
typedef struct {
    uint32_t tipo;               // t_io_tipo
    uint32_t parametro_numerico; // cantidad (STDIN) o milisegundos (SLEEP)
    uint32_t tamanio_datos;      // bytes del buffer que sigue (solo STDOUT)
    uint32_t direccion_fisica;    
} t_solicitud_io;

// ===================== Canal de interrupcion (puerto nuevo) =====================
//
// Antes, check_interrupt() leia de fd_scheduler (el mismo socket usado para
// recibir el PID a ejecutar y devolverlo), lo cual no tiene ningun mensaje
// de interrupcion definido del lado Scheduler: nunca se mandaba nada ahi,
// y ademas pisaba el protocolo de devolucion de pid.
//
// Se agrega un socket dedicado pura y exclusivamente para que el Scheduler
// le diga a una CPU especifica "desaloja al proceso que estas corriendo
// ahora". El Scheduler es servidor (escucha en este puerto), la CPU es
// cliente (se conecta una vez al arrancar, igual que hace con Scheduler,
// Kernel Memory y Memory Stick).
#define PUERTO_INTERRUPT "4448"
#define PUERTO_COMPACTACION "4449"
// Mensaje que manda el Scheduler por este socket: el pid a desalojar.
// La CPU lo compara contra el pid que esta ejecutando actualmente; si
// coincide, corta el ciclo de instrucciones en la proxima oportunidad
// (revisa el flag entre instruccion e instruccion, nunca a mitad de una).
typedef struct {
    uint32_t pid;
} t_interrupcion;

#endif