#include "codIO.h"
#include "protocolIO.h"

#include <stdio.h>
#include <stdint.h>
#include <string.h>
#include <unistd.h>
#include <sys/socket.h>

#include "sleep_io.h"
#include "stdin_io.h"
#include "stdout_io.h"

void iniciar_io(int socket_kernel, tipo_io tipo) {

    while(1) {

        op_code codigo;

        recv(
            socket_kernel,
            &codigo,
            sizeof(op_code),
            MSG_WAITALL
        );

        switch(codigo) {

            case IO_STDIN_OP:

                if(tipo == IO_STDIN) {

                    atender_stdin(socket_kernel);
                }

                break;

            case IO_STDOUT_OP:

                if(tipo == IO_STDOUT) {

                    atender_stdout(socket_kernel);
                }

                break;

            case IO_SLEEP_OP:

                if(tipo == IO_SLEEP) {

                    atender_sleep(socket_kernel);
                }

                break;

            default:

                printf("Operacion IO desconocida\n");
                break;
        }
    }
}