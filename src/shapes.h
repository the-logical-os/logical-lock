// M3 Expressive shape table. The analytic polar-radius functions here are mirrored
// in the GLSL SDF shader (renderer.cpp); keep both in sync.
#pragma once

namespace llock {

enum ShapeId {
  ShapeCircle = 0,
  ShapeSquircle,   // soft rounded square
  ShapeBurst,      // "soft burst" star (12 points)
  ShapeCookie,     // 9-sided scalloped cookie
  ShapeClover,     // 4-leaf clover
  ShapeFlower,     // sunny / flower (8 petals)
  ShapePentagon,   // soft pentagon
  ShapeTiltedSquare, // tilted rounded square
  ShapeCount
};

// Normalised polar radius of a shape (max radius ~= 1) at angle `theta` (radians).
float shapeRadius(int shape, float theta);
// Shapes cycled deterministically per character index (pop-in silhouettes).
int popShapeForIndex(int index);
// Shape the character settles into.
int settleShapeForIndex(int index);

} // namespace llock
