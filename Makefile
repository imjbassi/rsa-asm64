# Makefile
AS      = nasm
ASFLAGS = -f elf64 -g -F dwarf
LD      = gcc
LDFLAGS = -no-pie
TEST_CFLAGS = -O2 -Wall -Wextra -Werror -std=c11

OBJS = \
    bignum.o \
    modexp.o \
    gcd.o \
    primality.o \
    rsa_keygen.o \
    rsa_encrypt.o \
    rsa_decrypt.o \
    main.o

TEST_OBJS = \
    bignum.o \
    modexp.o \
    gcd.o \
    primality.o \
    rsa_keygen.o \
    rsa_encrypt.o \
    rsa_decrypt.o

all: rsa

%.o: %.asm
	$(AS) $(ASFLAGS) $< -o $@

rsa: $(OBJS)
	$(LD) $(LDFLAGS) -o $@ $(OBJS)

# Primitive-level tests: links the routines directly and checks them against
# C references. main.asm is excluded; the test defines the keygen globals.
tests/primitives_test: tests/test_primitives.c $(TEST_OBJS)
	$(LD) $(TEST_CFLAGS) -no-pie -o $@ tests/test_primitives.c $(TEST_OBJS)

test: rsa tests/primitives_test
	./run_tests.sh
	./tests/primitives_test

clean:
	rm -f $(OBJS) rsa tests/primitives_test

.PHONY: all test clean
