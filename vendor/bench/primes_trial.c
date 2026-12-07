/* bench/primes_trial.c — Logistics primes_trial.truck equivalent:
 * count primes below 2,000,000 by trial division (odd divisors only).
 * Expected: 148933. */
#include <stdio.h>
#include <stdbool.h>

#define LIMIT 2000000L

static bool is_prime(long n) {
    if (n < 2) return false;
    if (n < 4) return true;
    if (n % 2 == 0) return false;
    for (long d = 3; d * d <= n; d += 2)
        if (n % d == 0) return false;
    return true;
}

int main(void) {
    long count = 0;
    for (long n = 2; n < LIMIT; n++)
        if (is_prime(n)) count++;
    printf("primes below 2000000 (trial): %ld\n", count);
    return 0;
}
