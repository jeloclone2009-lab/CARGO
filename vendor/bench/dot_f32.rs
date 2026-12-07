// bench/dot_f32.rs — float32 dot product (truck twin)
fn main() {
    let n: usize = 4_000_000;
    let passes: usize = 50;
    let mut a: Vec<f32> = vec![0.0; n];
    let mut b: Vec<f32> = vec![0.0; n];
    let mut i: usize = 0;
    while i < n {
        a[i] = ((i % 97) as f32) * 0.001;
        b[i] = ((i % 89) as f32) * 0.001;
        i += 1;
    }
    let mut p: usize = 0;
    while p < passes {
        let mut acc: f32 = 0.0;
        let mut j: usize = 0;
        while j < n {
            acc = acc + a[j] * b[j];
            j += 1;
        }
        p += 1;
        let _keep = acc;
    }
    let mut acc2: f32 = 0.0;
    let mut j2: usize = 0;
    while j2 < n {
        acc2 = acc2 + a[j2] * b[j2];
        j2 += 1;
    }
    println!("dot_f32 sum {}", acc2 as i64);
}
