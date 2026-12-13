#include "workload.hpp"
int main() {
  exercise([](bool, int) { return 0; }, "kernel-wg");
}
