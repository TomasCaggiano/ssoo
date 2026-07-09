#ifndef PROTOCOLIO_H
#define PROTOCOLIO_H

// Sin cambios respecto del original: estos son los codigos de operacion
// que el Kernel Scheduler manda a un modulo IO (STDIN/STDOUT/SLEEP) para
// decirle "esto es lo que tenes que atender".
typedef enum {
    IO_STDIN_OP,
    IO_STDOUT_OP,
    IO_SLEEP_OP,
    IO_FIN
} op_code;

#endif