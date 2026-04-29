#include <utils/hello.h>
#include <utils/connect.h>
typedef enum {
    NEW,
    READY,
    EXEC,
    BLOCK,
    EXIT
} estado_t;

typedef struct {
    int pid;
    estado_t estado;
    // registros, pc, etc
} pcb_t;

void manejar_io(pcb_t* pcb, int tipo_io, void* datos) {
    pcb->estado = BLOCK;

    switch(tipo_io) {
        case IO_SLEEP:
            manejar_sleep(pcb, datos);
            break;
        case IO_STDIN:
            manejar_stdin(pcb, datos);
            break;
        case IO_STDOUT:
            manejar_stdout(pcb, datos);
            break;
    }

    // cuando termina la IO
    pcb->estado = READY;
    encolar_ready(pcb);
}

void* rutina_sleep(void* arg) {
    pcb_t* pcb = (pcb_t*) arg;

    usleep(pcb->tiempo_sleep * 1000);

    pcb->estado = READY;
    encolar_ready(pcb);

    return NULL;
}

void manejar_stdin(pcb_t* pcb, stdin_args* args) {
    int size = args->size;
    int dir_logica = args->direccion;

    char* buffer = malloc(size + 1);

    printf("Ingrese %d caracteres: ", size);
    fgets(buffer, size + 1, stdin);

    // enviar a memoria
    enviar_a_memoria(pcb->pid, dir_logica, buffer, size);

    free(buffer);
}

int main(int argc, char* argv[]) {
    saludar("io");
    int fd_conexion = creaConex("127.0.0.1","4445");
    handC(fd_conexion, MODULO_IO);
    return 0;
}
