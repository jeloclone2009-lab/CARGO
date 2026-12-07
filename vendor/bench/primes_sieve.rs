// bench/primes_sieve.rs — Logistics primes_sieve.truck equivalent:
// count primes below 2,000,000 (sieve of Eratosthenes), i64 cells so the
// memory layout matches the Logistics slice<int> version. Expected: 148933.
fn main() {
    let limit: i64 = 2_000_000;
    let mut sieve = vec![0i64; limit as usize];
    let mut count: i64 = 0;
    let mut i: i64 = 2;
    while i * i < limit {
        if sieve[i as usize] == 0 {
            let mut j = i * i;
            while j < limit {
                sieve[j as usize] = 1;
                j += i;
            }
        }
        i += 1;
    }
    let mut n: i64 = 2;
    while n < limit {
        if sieve[n as usize] == 0 {
            count += 1;
        }
        n += 1;
    }
    println!("primes below 2000000 (sieve): {}", count);
}
