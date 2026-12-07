/* bench/dot_f32.c — float32 dot product (truck twin) */
#include <stdio.h>
#include <stdlib.h>

#define N 4000000
#define PASSES 50

int main(void) {
  float *a = calloc(N, sizeof(float));
  float *b = calloc(N, sizeof(float));
  if (!a || !b) return 1;
  for (int i = 0; i < N; i++) {
    a[i] = (float)(i % 97) * 0.001f;
    b[i] = (float)(i % 89) * 0.001f;
  }
  for (int p = 0; p < PASSES; p++) {
    float acc = 0.0f;
    for (int j = 0; j < N; j++)
      acc = acc + a[j] * b[j];
    (void)acc;
  }
  float acc2 = 0.0f;
  for (int j = 0; j < N; j++)
    acc2 = acc2 + a[j] * b[j];
  printf("dot_f32 sum %lld\n", (long long)acc2);
  free(a); free(b);
  return 0;
}
