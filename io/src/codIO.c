#include "codIO.h"
#include <utils/connect.h>
#include <stdio.h>
#include <stdint.h>
#include <string.h>
#include <unistd.h>
#include <sys/socket.h>
#include <commons/log.h>

#include "protocolIO.h" 
#include "sleep_io.h"
#include "stdin_io.h"
#include "stdout_io.h"

void iniciar_io(int socket_kernel, tipo_io tipo, t_log* logger) {

    while(1) {

        op_code codigo;

        int r = recv(socket_kernel, &codigo, sizeof(op_code), MSG_WAITALL);
        if (r <= 0) break; // Scheduler se desconecto

        switch(codigo) {

            case IO_STDIN_OP:
                if(tipo == IO_STDIN)
                    atender_stdin(socket_kernel, logger);
                break;

            case IO_STDOUT_OP:
                if(tipo == IO_STDOUT)
                    atender_stdout(socket_kernel, logger);
                break;

            case IO_SLEEP_OP:
                if(tipo == IO_SLEEP)
                    atender_sleep(socket_kernel, logger);
                break;

            default:
                log_warning(logger, "Operacion IO desconocida: %d", codigo);
                break;
        }
    }
}