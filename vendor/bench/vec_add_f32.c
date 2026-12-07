/* bench/vec_add_f32.c — float32 vector addition: memory throughput (truck twin) */
#include <stdio.h>
#include <stdlib.h>

#define N 4000000
#define PASSES 50

int main(void) {
  float *a = calloc(N, sizeof(float));
  float *b = calloc(N, sizeof(float));
  float *c = calloc(N, sizeof(float));
  if (!a || !b || !c) return 1;
  for (int i = 0; i < N; i++) {
    a[i] = (float)(i % 97);
    b[i] = (float)(i % 89);
  }
  for (int p = 0; p < PASSES; p++)
    for (int j = 0; j < N; j++)
      c[j] = a[j] + b[j];
  long long sum = 0;
  for (int k = 0; k < N; k++)
    sum += (int)c[k];
  printf("vec_add_f32 sum %lld\n", sum);
  free(a); free(b); free(c);
  return 0;
}
