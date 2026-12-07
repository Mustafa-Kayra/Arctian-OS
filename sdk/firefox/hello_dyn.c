/* Minimal dynamic musl ELF64 smoke test binary for Arctian OS Phase 1-3 verification */
#include <stdio.h>
#include <unistd.h>

int main(int argc, char **argv) {
    printf("hello_dyn: musl dynamic linker OK! pid=%d argc=%d argv0=%s\n",
           (int)getpid(), argc, (argc > 0 && argv[0]) ? argv[0] : "(null)");
    return 0;
}
