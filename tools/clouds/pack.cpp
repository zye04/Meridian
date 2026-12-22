// Packs the clouds of simulate or refine for the engine: pack IN OUT.clouds [FLOOR]
// FLOOR is the height (m) of the file's lowest cell: refine's Z0.
#include "pack.h"

int main(int count, char **args) {
  clouds::need(count > 2, "pack IN OUT.clouds [FLOOR]");
  FILE *f = fopen(args[1], "rb");
  clouds::need(f, "cannot open IN");
  int size[2];
  float cell[2];
  clouds::need(fread(size, 4, 2, f) == 2 && fread(cell, 4, 2, f) == 2, "IN ends early");
  std::vector<float> e(size_t(size[0]) * size[0] * size[1]);
  clouds::need(fread(e.data(), 4, e.size(), f) == e.size(), "IN ends early");
  fclose(f);
  clouds::pack(args[2], e.data(), size[0], size[1], cell[0], cell[1], count > 3 ? float(atof(args[3])) : 0, {});
}
