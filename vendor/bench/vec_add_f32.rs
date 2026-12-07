// bench/vec_add_f32.rs — float32 vector addition: memory throughput (truck twin)
fn main() {
    let n: usize = 4_000_000;
    let passes: usize = 50;
    let mut a: Vec<f32> = vec![0.0; n];
    let mut b: Vec<f32> = vec![0.0; n];
    let mut c: Vec<f32> = vec![0.0; n];
    let mut i: usize = 0;
    while i < n {
        a[i] = (i % 97) as f32;
        b[i] = (i % 89) as f32;
        i += 1;
    }
    let mut p: usize = 0;
    while p < passes {
        let mut j: usize = 0;
        while j < n {
            c[j] = a[j] + b[j];
            j += 1;
        }
        p += 1;
    }
    let mut sum: i64 = 0;
    let mut k: usize = 0;
    while k < n {
        sum += c[k] as i64;
        k += 1;
    }
    println!("vec_add_f32 sum {}", sum);
}
