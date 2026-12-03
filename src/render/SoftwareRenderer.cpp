#include "render/Renderer.h"

namespace pe {

// No GPU renderer off Windows: CanvasView paints with Qt instead.
std::unique_ptr<Renderer> createNativeRenderer() { return nullptr; }

} // namespace pe
