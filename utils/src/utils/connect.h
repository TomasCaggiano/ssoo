#ifndef CONNECT_H_
#define CONNECT_H_
#include<netdb.h>

int creaConex(char* ip, char* puerto);
int inicServ(char* puerto);
void handC(int fd_conexion);
void handS(int fd_escucha);

#endif