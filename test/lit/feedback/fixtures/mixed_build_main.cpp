#include <cstdint>
#include <cstdio>
extern "C" int32_t tf_add(int32_t, int32_t);
int main() { std::printf("%d\n", tf_add(20, 22)); return 0; }
