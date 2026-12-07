/* bench/matmul_f32.c — 192x192 float32 matmul, 2 passes (truck twin) */
#include <stdio.h>
#include <stdlib.h>

#define M 192

int main(void) {
  float *a = calloc(M * M, sizeof(float));
  float *b = calloc(M * M, sizeof(float));
  float *c = calloc(M * M, sizeof(float));
  if (!a || !b || !c) return 1;
  for (int i = 0; i < M * M; i++) {
    a[i] = (float)(i % 13) * 8.0f;
    b[i] = (float)(i % 7) * 8.0f;
  }
  for (int p = 0; p < 2; p++)
    for (int ii = 0; ii < M; ii++)
      for (int kk = 0; kk < M; kk++) {
        float aik = a[ii * M + kk];
        for (int j = 0; j < M; j++)
          c[ii * M + j] = c[ii * M + j] + aik * b[kk * M + j];
      }
  long long sum = 0;
  for (int k = 0; k < M * M; k++)
    sum += (int)c[k];
  printf("matmul_f32 sum %lld\n", sum);
  free(a); free(b); free(c);
  return 0;
}
