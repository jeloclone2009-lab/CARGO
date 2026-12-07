/* bench/primes_sieve.c — Logistics primes_sieve.truck equivalent:
 * count primes below 2,000,000 (sieve of Eratosthenes), long cells so the
 * memory layout matches the Logistics slice<int> version. Expected: 148933. */
#include <stdio.h>
#include <stdlib.h>

#define LIMIT 2000000L

int main(void) {
    long *sieve = calloc((size_t)LIMIT, sizeof(long));
    long count = 0;
    for (long i = 2; i * i < LIMIT; i++) {
        if (sieve[i] == 0) {
            for (long j = i * i; j < LIMIT; j += i) sieve[j] = 1;
        }
    }
    for (long n = 2; n < LIMIT; n++) {
        if (sieve[n] == 0) count++;
    }
    printf("primes below 2000000 (sieve): %ld\n", count);
    free(sieve);
    return 0;
}
