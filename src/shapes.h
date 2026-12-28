// M3 Expressive 2D SDF shapes. Mirrored 1:1 in the GLES3 fragment shaders (renderer.cpp).
#pragma once

namespace llock {

// Soft Material 3 password dot shapes + circle morph target, plus two cookie bubble shapes.
enum PasswordShapeId {
  PwSquircle = 0,
  PwClover4Leaf = 1,
  PwRoundedDiamond = 2,
  PwSoftPill = 3,
  PwSimpleDot = 4,
  PwPentagon = 5,
  PwCookiePill = 6,
  PwShapeCount = 7,
  PwDiamond = PwRoundedDiamond,
  PwPill = PwSoftPill
};

// Number of expressive shapes cycled while typing (before each dot settles to a circle).
inline constexpr int kPasswordExpressiveShapeCount = 4;

// Cycles soft M3 shapes (squircle, clover, rounded diamond, soft pill) by index.
int passwordShapeForIndex(int index);

// True 2D signed distance in px (negative inside, positive outside) for a shape.
float shapeSignedDistance(int shapeId, float px, float py, float halfSize);

// Shape SDF with rotation (radians) and morph toward a clean circle (0 = shape, 1 = circle).
float shapeSignedDistanceMorph(int shapeId, float px, float py, float halfSize, float morph,
                               float rotationRad);

// True 2D signed distance in px for MaterialCookie / SineCookie body.
float cookieSignedDistance(float px, float py, float radius, int sides, bool useSineCookie,
                           float rotationRad);

} // namespace llock
