// bench/matmul_f32.rs — 192x192 float32 matmul, 2 passes (truck twin)
fn main() {
    let m: usize = 192;
    let mut a: Vec<f32> = vec![0.0; m * m];
    let mut b: Vec<f32> = vec![0.0; m * m];
    let mut c: Vec<f32> = vec![0.0; m * m];
    let mut i: usize = 0;
    while i < m * m {
        a[i] = ((i % 13) as f32) * 8.0;
        b[i] = ((i % 7) as f32) * 8.0;
        i += 1;
    }
    let mut p: usize = 0;
    while p < 2 {
        let mut ii: usize = 0;
        while ii < m {
            let mut kk: usize = 0;
            while kk < m {
                let aik: f32 = a[ii * m + kk];
                let mut j: usize = 0;
                while j < m {
                    c[ii * m + j] = c[ii * m + j] + aik * b[kk * m + j];
                    j += 1;
                }
                kk += 1;
            }
            ii += 1;
        }
        p += 1;
    }
    let mut sum: i64 = 0;
    let mut k: usize = 0;
    while k < m * m {
        sum += c[k] as i64;
        k += 1;
    }
    println!("matmul_f32 sum {}", sum);
}
