#include <stdio.h>

/* Diz olá a quem pedir. */
int main(int argc, char **argv)
{
	const char *nome = argc > 1 ? argv[1] : "mundo";
	int n;

	printf("Olá, %s!\n", nome);
	return 0;
}
