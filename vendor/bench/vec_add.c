/* bench/vec_add.c — vector addition: memory throughput (truck twin) */
#include <stdio.h>
#include <stdlib.h>

#define N 4000000
#define PASSES 50

int main(void) {
  int32_t *a = calloc(N, sizeof(int32_t));
  int32_t *b = calloc(N, sizeof(int32_t));
  int32_t *c = calloc(N, sizeof(int32_t));
  if (!a || !b || !c) return 1;
  for (int i = 0; i < N; i++) {
    a[i] = (int32_t)(i % 97);
    b[i] = (int32_t)(i % 89);
  }
  for (int p = 0; p < PASSES; p++)
    for (int j = 0; j < N; j++)
      c[j] = a[j] + b[j];
  long long sum = 0;
  for (int k = 0; k < N; k++)
    sum += c[k];
  printf("vec_add sum %lld\n", sum);
  free(a); free(b); free(c);
  return 0;
}
