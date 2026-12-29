#include <stdio.h>

extern char **environ;

int main(void) {
    for (char **p = environ; *p; p++) {
        puts(*p);
    }
	return 0;
}

