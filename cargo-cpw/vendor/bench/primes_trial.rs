// bench/primes_trial.rs — Logistics primes_trial.truck equivalent:
// count primes below 2,000,000 by trial division. Expected: 148933.
fn main() {
    let limit: i64 = 2_000_000;
    let mut count: i64 = 0;
    let mut n: i64 = 2;
    while n < limit {
        let mut prime = true;
        let mut d: i64 = 2;
        while d * d <= n {
            if n % d == 0 {
                prime = false;
                break;
            }
            d += 1;
        }
        if prime {
            count += 1;
        }
        n += 1;
    }
    println!("primes below 2000000 (trial): {}", count);
}
