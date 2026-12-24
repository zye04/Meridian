#include <meridian/renderer/renderer.h>

#include <algorithm>
#include <cmath>

namespace meridian {

Atmosphere Atmosphere::raised(float km) const {
  // Each part thins out by its own height: exp(-(h + km) / H) = exp(-km / H) exp(-h / H).
  Atmosphere to = *this;
  const float haze = std::exp(-km / mieScaleHeight);
  to.rayleighScattering = rayleighScattering * std::exp(-km / rayleighScaleHeight);
  to.mieScattering = mieScattering * haze;
  to.mieExtinction = mieExtinction * haze;
  to.mieBackground = mieBackground * std::exp(-km / mieBackgroundScaleHeight) / haze; // a share of the layer's
  if (mieLayerTop > 0.0f) { // 0 means that it has none
    to.mieLayerTop = std::max(mieLayerTop - km, 1e-3f);
  }
  to.ozonePeak = ozonePeak - km;
  return to;
}

} // namespace meridian
