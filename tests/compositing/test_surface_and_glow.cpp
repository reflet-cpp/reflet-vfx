#include <reflet_tests/internal/test_framework.h>

#include <gtest/gtest.h>

#include <reflet_graphics/color/color.h>
#include <reflet_graphics/vector/glow.h>
#include <reflet_kits/vfx/blur/blur.h>
#include <reflet_graphics/compositing/region.h>
#include <reflet_graphics/compositing/render_cache.h>
#include <reflet_graphics/rendering/resources/shader.h>
#include <reflet_graphics/vector/shapes.h>
#include <reflet_graphics/compositing/surface.h>

using namespace reflet;

TEST(SurfaceTest, LayoutWithGpuOptimalSymmetry) {
  const Bounds card_bounds(50.0f, 50.0f, 300.0f, 150.0f);
  const float stripe_w = 4.0f;
  const float r = 12.0f;

  // Left stripe
  const SurfaceGeometry left_geom = SurfaceLayout::compute(card_bounds, EdgeStripeSide::Left,
                                                           stripe_w, r);
  EXPECT_TRUE(left_geom.has_stripe);
  EXPECT_FLOAT_EQ(left_geom.stripe_bounds.width, stripe_w);
  EXPECT_FLOAT_EQ(left_geom.stripe_bounds.x, card_bounds.x);
  EXPECT_FLOAT_EQ(left_geom.card_bounds.x, card_bounds.x + stripe_w);
  EXPECT_EQ(left_geom.stripe_radii.symmetry(), CornerSymmetry::kLeftRounded);
  EXPECT_EQ(left_geom.card_radii.symmetry(), CornerSymmetry::kRightRounded);

  // Right stripe
  const SurfaceGeometry right_geom = SurfaceLayout::compute(card_bounds, EdgeStripeSide::Right,
                                                            stripe_w, r);
  EXPECT_TRUE(right_geom.has_stripe);
  EXPECT_EQ(right_geom.stripe_radii.symmetry(), CornerSymmetry::kRightRounded);
  EXPECT_EQ(right_geom.card_radii.symmetry(), CornerSymmetry::kLeftRounded);

  // Top stripe
  const SurfaceGeometry top_geom = SurfaceLayout::compute(card_bounds, EdgeStripeSide::Top,
                                                          stripe_w, r);
  EXPECT_TRUE(top_geom.has_stripe);
  EXPECT_EQ(top_geom.stripe_radii.symmetry(), CornerSymmetry::kTopRounded);
  EXPECT_EQ(top_geom.card_radii.symmetry(), CornerSymmetry::kBottomRounded);

  // Bottom stripe
  const SurfaceGeometry bot_geom = SurfaceLayout::compute(card_bounds, EdgeStripeSide::Bottom,
                                                          stripe_w, r);
  EXPECT_TRUE(bot_geom.has_stripe);
  EXPECT_EQ(bot_geom.stripe_radii.symmetry(), CornerSymmetry::kBottomRounded);
  EXPECT_EQ(bot_geom.card_radii.symmetry(), CornerSymmetry::kTopRounded);

  // None
  const SurfaceGeometry none_geom = SurfaceLayout::compute(card_bounds, EdgeStripeSide::None,
                                                           stripe_w, r);
  EXPECT_FALSE(none_geom.has_stripe);
  EXPECT_EQ(none_geom.card_radii.symmetry(), CornerSymmetry::kUniform);
}

TEST(GlowTest, GaussianShadowAndGlowRings) {
  const Bounds base(10.0f, 20.0f, 100.0f, 50.0f);
  const CornerRadii radii(8.0f);
  const Color glow_col(10, 132, 255, 200);

  // Glow ring
  const GlowRing ring0 = Glow::computeRing(base, radii, glow_col, 0, 6, 12.0f, GlowStyle::Smooth);
  EXPECT_TRUE(ring0.valid);
  EXPECT_FLOAT_EQ(ring0.bounds.x, base.x); // step 0 has 0 expansion

  const GlowRing ring4 = Glow::computeRing(base, radii, glow_col, 4, 6, 12.0f, GlowStyle::Smooth);
  EXPECT_TRUE(ring4.valid);
  EXPECT_LT(ring4.bounds.x, base.x); // expanded outward
  EXPECT_LT(ring4.color.a(), ring0.color.a()); // smooth decay

  const GlowRing ring5 = Glow::computeRing(base, radii, glow_col, 5, 6, 12.0f, GlowStyle::Smooth);
  EXPECT_FALSE(ring5.valid); // Outer edge fades to 0 alpha, correctly pruned

  // Gaussian shadow ring
  const GlowRing g_ring = Glow::computeGaussianShadowRing(base, 8.0f, Color(0, 0, 0, 150),
                                                          Color(0, 0, 0, 0), 2, 8, 1.5f);
  EXPECT_TRUE(g_ring.valid);
  EXPECT_LT(g_ring.bounds.x, base.x);

  // Radial glow ring
  const GlowRing r_ring = Glow::computeRadialGlowRing(Point(50.0f, 50.0f), 20.0f, glow_col, 3, 6,
                                                      15.0f);
  EXPECT_TRUE(r_ring.valid);
  EXPECT_GT(r_ring.bounds.width, 40.0f);
}

TEST(ShaderAndPostEffectTest, PreInitState) {
  ShaderCache cache;
  EXPECT_FALSE(cache.isInitialized());
  EXPECT_FALSE(cache.allValid());
  EXPECT_EQ(cache.validCount(), 0);

  Blur blur;
  EXPECT_FALSE(blur.isInitialized());
  EXPECT_GT(blur.radius(), 0.0f);
  blur.setRadius(12.0f);
  EXPECT_FLOAT_EQ(blur.radius(), 12.0f);
  blur.setType(BlurType::Frosted);
  EXPECT_EQ(blur.type(), BlurType::Frosted);

  CachedLayer cached_layer;
  EXPECT_FALSE(cached_layer.isValid());
  EXPECT_TRUE(cached_layer.isDirty());
  cached_layer.invalidate();
  EXPECT_TRUE(cached_layer.isDirty());
}

TEST(RegionTest, DirtyRectUnionAndClear) {
  Region region;
  region.setBounds(0, 0, 1080, 2400);
  EXPECT_TRUE(region.hasDamage());
  region.clearDamage();
  EXPECT_FALSE(region.hasDamage());

  region.invalidateRect(IBounds(100, 200, 300, 400));
  EXPECT_TRUE(region.hasDamage());
  EXPECT_EQ(region.dirtyRect().x, 100);
  EXPECT_EQ(region.dirtyRect().y, 200);
  EXPECT_EQ(region.dirtyRect().width, 300);
  EXPECT_EQ(region.dirtyRect().height, 400);

  region.invalidateRect(IBounds(600, 700, 100, 100));
  const IBounds dirty = region.dirtyRect();
  EXPECT_EQ(dirty.x, 100);
  EXPECT_EQ(dirty.y, 200);
  EXPECT_EQ(dirty.width, 600);
  EXPECT_EQ(dirty.height, 600);

  region.clearDamage();
  EXPECT_FALSE(region.hasDamage());
}

TEST(RegionTest, DamagePropagatesToParent) {
  Region parent;
  parent.setBounds(10, 20, 300, 200);
  Region child;
  child.setBounds(40, 50, 60, 30);
  parent.addRegion(&child);
  parent.clearDamage();
  child.clearDamage();
  EXPECT_FALSE(parent.hasDamage());

  child.invalidateRect(IBounds(3, 4, 10, 12));
  EXPECT_TRUE(parent.hasDamage());
  const IBounds dirty = parent.dirtyRect();
  EXPECT_EQ(dirty.x, 43);
  EXPECT_EQ(dirty.y, 54);
  EXPECT_EQ(dirty.width, 10);
  EXPECT_EQ(dirty.height, 12);
}

TEST(RegionTest, DestructorRaiiSafety) {
  // Test 1: Destroying a child removes it from parent
  Region parent;
  parent.setBounds(0, 0, 500, 500);
  parent.clearDamage();
  {
    Region child;
    child.setBounds(50, 50, 100, 100);
    parent.addRegion(&child);
    EXPECT_EQ(child.parent(), &parent);

    child.invalidateRect(IBounds(10, 10, 20, 20));
    EXPECT_TRUE(parent.hasDamage());
    parent.clearDamage();
  }
  // child is destroyed now.
  // Parent should be completely unaffected, no dangling pointer crash on invalidate/clear.
  parent.invalidateRect(IBounds(0, 0, 50, 50));
  EXPECT_TRUE(parent.hasDamage());
  parent.clearDamage();
  EXPECT_FALSE(parent.hasDamage());

  // Test 2: Destroying parent nulls child->parent()
  Region child2;
  child2.setBounds(10, 10, 100, 100);
  {
    Region parent2;
    parent2.setBounds(0, 0, 400, 400);
    parent2.addRegion(&child2);
    EXPECT_EQ(child2.parent(), &parent2);
  }
  // parent2 is destroyed now.
  EXPECT_EQ(child2.parent(), nullptr);

  // Invalidate orphaned child: should not crash or propagate to dead parent
  child2.invalidateRect(IBounds(5, 5, 10, 10));
  EXPECT_TRUE(child2.hasDamage());
}
