/* bin2c: turns a file into a C array (used for the built-in font) */
#include <stdio.h>
int main(int argc, char **argv) {
	if (argc < 3) return 1;
	FILE *f = fopen(argv[1], "rb");
	if (!f) return 1;
	printf("unsigned char %s[] = {\n", argv[2]);
	int c;
	unsigned n = 0;
	while ((c = fgetc(f)) != EOF) {
		printf("%s0x%02x,", n % 16 ? "" : "  ", c);
		if (++n % 16 == 0) printf("\n");
	}
	printf("\n};\nunsigned int %s_len = %u;\n", argv[2], n);
	fclose(f);
	return 0;
}
