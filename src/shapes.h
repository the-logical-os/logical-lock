// M3 Expressive 2D SDF shapes. Mirrored 1:1 in the GLES3 fragment shaders (renderer.cpp).
#pragma once

namespace llock {

// Exact 7 password character shapes from ii/modules/ii/lock/PasswordChars.qml + simple dot.
enum PasswordShapeId {
  PwClover4Leaf = 0,
  PwArrow = 1,
  PwPill = 2,
  PwSoftBurst = 3,
  PwDiamond = 4,
  PwClamShell = 5,
  PwPentagon = 6,
  PwSimpleDot = 7,
  PwShapeCount = 8
};

// Returns PwClover4Leaf..PwPentagon cycling deterministically by index (i % 7).
int passwordShapeForIndex(int index);

// True 2D signed distance in px (negative inside, positive outside) for PasswordChars shapes.
float shapeSignedDistance(int shapeId, float px, float py, float halfSize);

// True 2D signed distance in px for MaterialCookie / SineCookie body.
float cookieSignedDistance(float px, float py, float radius, int sides, bool useSineCookie,
                           float rotationRad);

} // namespace llock
