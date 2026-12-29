#pragma once
typedef struct w3_file FILE; extern FILE *__stderrp;
#define stderr __stderrp
int fprintf(FILE *, const char *, ...);
int snprintf(char *, unsigned long, const char *, ...);
