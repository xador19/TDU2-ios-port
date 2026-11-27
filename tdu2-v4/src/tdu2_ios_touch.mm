// tdu2 - iOS on-screen touch controls: a transparent view over the game's that turns touches
// into the pad tdu2_touch.h reports to the game.
//
//   left side         a stick where the thumb lands (steering, menus)
//   right side        a drag anywhere off the buttons is the right stick (camera)
//   bottom right      GAS (right trigger) and BRAKE (left trigger)
//   above them        A B X Y
//   top               LB, BACK, the settings menu, START, RB
//   left, above stick the D-pad
//
// The view hides, and reports nothing, while a game controller is connected (mode 2).

#define TDU2_TOUCH_STATE_ONLY 1
#include "tdu2_touch.h"

#import <GameController/GameController.h>
#import <QuartzCore/QuartzCore.h>
#import <UIKit/UIKit.h>

#include <algorithm>
#include <cmath>
#include <functional>
#include <vector>

namespace {

enum class Kind { kButton, kLeftTrigger, kRightTrigger, kMenu };

struct Control {
  Kind kind;
  uint16_t button;
  // Center as fractions of the safe area's width and height, plus an offset and the radius in
  // fractions of its height (so the D-pad and the face buttons stay round and evenly spaced).
  CGFloat fx, fy, dx, dy, radius;
  NSString* label;
  CAShapeLayer* layer = nil;
  UITouch* touch = nil;
  CGPoint center = CGPointZero;
  CGFloat radius_points = 0;
};

constexpr CGFloat kIdleOpacity = 0.30, kHeldOpacity = 0.70;

std::function<void(const char*)> g_log;

UIView* FindMetalViewUnder(UIView* view) {
  if ([view.layer isKindOfClass:[CAMetalLayer class]]) return view;
  for (UIView* subview in view.subviews) {
    if (UIView* found = FindMetalViewUnder(subview)) return found;
  }
  return nil;
}

// The game's Metal view (SDL's), in whichever window has it.
UIView* FindGameView() {
  for (UIScene* scene in UIApplication.sharedApplication.connectedScenes) {
    if (![scene isKindOfClass:[UIWindowScene class]]) continue;
    for (UIWindow* window in static_cast<UIWindowScene*>(scene).windows) {
      if (UIView* found = FindMetalViewUnder(window)) return found;
    }
  }
  return nil;
}

}  // namespace

@interface Tdu2TouchView : UIView
- (instancetype)initWithFrame:(CGRect)frame mode:(int)mode menu:(std::function<void()>)menu;
@end

@implementation Tdu2TouchView {
  std::vector<Control> _controls;
  std::function<void()> _menu;
  int _mode;
  UITouch* _leftTouch;
  UITouch* _rightTouch;
  CGPoint _leftOrigin, _rightOrigin;
  CAShapeLayer* _stickBase;
  CAShapeLayer* _stickKnob;
  CGPoint _stickRest;
  CGFloat _stickRadius;
  CGFloat _cameraRadius;
  NSTimer* _onTopTimer;
}

- (instancetype)initWithFrame:(CGRect)frame mode:(int)mode menu:(std::function<void()>)menu {
  if (!(self = [super initWithFrame:frame])) return nil;
  _menu = std::move(menu);
  _mode = mode;
  self.multipleTouchEnabled = YES;
  self.exclusiveTouch = NO;
  self.backgroundColor = UIColor.clearColor;
  self.autoresizingMask = UIViewAutoresizingFlexibleWidth | UIViewAutoresizingFlexibleHeight;
  using tdu2::touch::kA;
  using tdu2::touch::kB;
  using tdu2::touch::kX;
  using tdu2::touch::kY;
  _controls = {
      {Kind::kRightTrigger, 0, 0.90, 0.78, 0, 0, 0.125, @"GAS"},
      {Kind::kLeftTrigger, 0, 0.90, 0.78, -0.29, 0.03, 0.105, @"BRAKE"},
      {Kind::kButton, kA, 0.90, 0.38, -0.17, 0.095, 0.062, @"A"},
      {Kind::kButton, kB, 0.90, 0.38, -0.03, 0, 0.062, @"B"},
      {Kind::kButton, kX, 0.90, 0.38, -0.31, 0, 0.062, @"X"},
      {Kind::kButton, kY, 0.90, 0.38, -0.17, -0.095, 0.062, @"Y"},
      {Kind::kButton, tdu2::touch::kRightShoulder, 0.93, 0.10, 0, 0, 0.06, @"RB"},
      {Kind::kButton, tdu2::touch::kLeftShoulder, 0.07, 0.10, 0, 0, 0.06, @"LB"},
      {Kind::kButton, tdu2::touch::kBack, 0.5, 0.075, -0.15, 0, 0.048, @"BACK"},
      {Kind::kMenu, 0, 0.5, 0.075, 0, 0, 0.048, @"MENU"},
      {Kind::kButton, tdu2::touch::kStart, 0.5, 0.075, 0.15, 0, 0.048, @"START"},
      {Kind::kButton, tdu2::touch::kDpadUp, 0.10, 0.36, 0, -0.085, 0.05, @"\u25B2\uFE0E"},
      {Kind::kButton, tdu2::touch::kDpadDown, 0.10, 0.36, 0, 0.085, 0.05, @"\u25BC\uFE0E"},
      {Kind::kButton, tdu2::touch::kDpadLeft, 0.10, 0.36, -0.085, 0, 0.05, @"\u25C0\uFE0E"},
      {Kind::kButton, tdu2::touch::kDpadRight, 0.10, 0.36, 0.085, 0, 0.05, @"\u25B6\uFE0E"},
  };
  for (Control& control : _controls) {
    control.layer = [self makeCircleWithLabel:control.label];
    [self.layer addSublayer:control.layer];
  }
  _stickBase = [self makeCircleWithLabel:nil];
  _stickKnob = [self makeCircleWithLabel:nil];
  _stickKnob.fillColor = [UIColor colorWithWhite:1 alpha:0.55].CGColor;
  [self.layer addSublayer:_stickBase];
  [self.layer addSublayer:_stickKnob];
  NSNotificationCenter* center = NSNotificationCenter.defaultCenter;
  [center addObserver:self
             selector:@selector(controllersChanged)
                 name:GCControllerDidConnectNotification
               object:nil];
  [center addObserver:self
             selector:@selector(controllersChanged)
                 name:GCControllerDidDisconnectNotification
               object:nil];
  [self controllersChanged];
  return self;
}

- (CAShapeLayer*)makeCircleWithLabel:(NSString*)label {
  CAShapeLayer* circle = [CAShapeLayer layer];
  circle.fillColor = [UIColor colorWithWhite:0 alpha:0.35].CGColor;
  circle.strokeColor = [UIColor colorWithWhite:1 alpha:0.9].CGColor;
  circle.lineWidth = 1.5;
  circle.opacity = kIdleOpacity;
  // No implicit animations: the knob follows the finger at once.
  circle.actions = @{@"position" : [NSNull null], @"opacity" : [NSNull null],
                     @"path" : [NSNull null], @"bounds" : [NSNull null]};
  if (label) {
    CATextLayer* text = [CATextLayer layer];
    text.string = label;
    text.alignmentMode = kCAAlignmentCenter;
    text.foregroundColor = UIColor.whiteColor.CGColor;
    text.contentsScale = UIScreen.mainScreen.scale;
    text.actions = circle.actions;
    text.name = @"label";
    [circle addSublayer:text];
  }
  return circle;
}

- (void)setCircle:(CAShapeLayer*)circle center:(CGPoint)center radius:(CGFloat)radius {
  circle.bounds = CGRectMake(0, 0, radius * 2, radius * 2);
  circle.position = center;
  circle.path = [UIBezierPath bezierPathWithOvalInRect:circle.bounds].CGPath;
  for (CALayer* sublayer in circle.sublayers) {
    if (![sublayer isKindOfClass:[CATextLayer class]]) continue;
    CATextLayer* text = static_cast<CATextLayer*>(sublayer);
    const NSUInteger length = [static_cast<NSString*>(text.string) length];
    const CGFloat size = length > 2 ? radius * 0.46 : radius * 0.85;
    text.fontSize = size;
    text.frame = CGRectMake(0, radius - size * 0.62, radius * 2, size * 1.3);
  }
}

- (void)layoutSubviews {
  [super layoutSubviews];
  const CGRect area = UIEdgeInsetsInsetRect(self.bounds, self.safeAreaInsets);
  const CGFloat width = area.size.width, height = area.size.height;
  for (Control& control : _controls) {
    control.center = CGPointMake(area.origin.x + control.fx * width + control.dx * height,
                                 area.origin.y + control.fy * height + control.dy * height);
    control.radius_points = control.radius * height;
    [self setCircle:control.layer center:control.center radius:control.radius_points];
  }
  _stickRest = CGPointMake(area.origin.x + 0.10 * width + 0.06 * height,
                           area.origin.y + 0.76 * height);
  _stickRadius = 0.15 * height;
  _cameraRadius = 0.20 * height;
  if (!_leftTouch) [self showStickAt:_stickRest knob:_stickRest];
}

- (void)showStickAt:(CGPoint)base knob:(CGPoint)knob {
  [self setCircle:_stickBase center:base radius:_stickRadius];
  [self setCircle:_stickKnob center:knob radius:_stickRadius * 0.45];
  _stickKnob.opacity = _leftTouch ? kHeldOpacity : kIdleOpacity;
}

- (void)controllersChanged {
  const NSUInteger controllers = GCController.controllers.count;
  const bool hide = _mode == 0 || (_mode == 2 && controllers > 0);
  if (g_log) {
    g_log([NSString stringWithFormat:@"touch controls %s (%lu game controllers connected)",
                                     hide ? "hidden" : "shown",
                                     static_cast<unsigned long>(controllers)]
              .UTF8String);
  }
  if (hide == self.hidden) return;
  self.hidden = hide;
  if (hide) [self releaseAll];
}

// The controls belong over the game's Metal view, as the last view of its parent. At the start
// that view may not exist yet, or the key window is SDL's launch screen, which goes away after a
// second with whatever was put in it; and SDL adds the Metal view to its parent after this one
// (again when it remakes it), which would cover the controls and take their touches. So twice a
// second: move to the Metal view's parent if this is not in it, and be its last subview.
- (void)stayOnTop {
  UIView* metal = FindGameView();
  UIView* parent = metal ? (metal.superview ?: metal) : self.superview;
  if (!parent) return;
  if (self.superview != parent) {
    [self releaseAll];
    self.frame = parent.bounds;
    [parent addSubview:self];
    if (g_log) {
      g_log([NSString stringWithFormat:@"touch controls moved over the game's view (%.0fx%.0f)",
                                       parent.bounds.size.width, parent.bounds.size.height]
                .UTF8String);
    }
  } else if (parent.subviews.lastObject != self) {
    [parent bringSubviewToFront:self];
    if (g_log) g_log("touch controls brought back over the game's view");
  }
}

- (void)didMoveToSuperview {
  [super didMoveToSuperview];
  if (self.superview && !_onTopTimer) {
    _onTopTimer = [NSTimer scheduledTimerWithTimeInterval:0.5
                                                   target:self
                                                 selector:@selector(stayOnTop)
                                                 userInfo:nil
                                                  repeats:YES];
  }
}

- (void)releaseAll {
  for (Control& control : _controls) {
    control.touch = nil;
    control.layer.opacity = kIdleOpacity;
  }
  _leftTouch = nil;
  _rightTouch = nil;
  [self showStickAt:_stickRest knob:_stickRest];
  [self publishWithLeft:CGPointZero right:CGPointZero];
}

// Sticks as fractions (-1..1, right and up positive); buttons and triggers from the controls.
- (void)publishWithLeft:(CGPoint)left right:(CGPoint)right {
  tdu2::touch::PadState& pad = tdu2::touch::Pad();
  uint16_t buttons = 0;
  uint8_t left_trigger = 0, right_trigger = 0;
  for (const Control& control : _controls) {
    if (!control.touch) continue;
    if (control.kind == Kind::kButton) buttons |= control.button;
    if (control.kind == Kind::kLeftTrigger) left_trigger = 255;
    if (control.kind == Kind::kRightTrigger) right_trigger = 255;
  }
  auto axis = [](CGFloat value) {
    return int16_t(std::lround(std::clamp<CGFloat>(value, -1, 1) * 32767));
  };
  pad.buttons.store(buttons, std::memory_order_relaxed);
  pad.left_trigger.store(left_trigger, std::memory_order_relaxed);
  pad.right_trigger.store(right_trigger, std::memory_order_relaxed);
  pad.left_x.store(axis(left.x), std::memory_order_relaxed);
  pad.left_y.store(axis(left.y), std::memory_order_relaxed);
  pad.right_x.store(axis(right.x), std::memory_order_relaxed);
  pad.right_y.store(axis(right.y), std::memory_order_relaxed);
  pad.packet.fetch_add(1, std::memory_order_relaxed);
}

// A stick's deflection from a drag: full at `radius`, a circle (not a square).
static CGPoint Deflection(CGPoint origin, CGPoint now, CGFloat radius) {
  CGFloat x = (now.x - origin.x) / radius, y = (origin.y - now.y) / radius;
  const CGFloat length = std::sqrt(x * x + y * y);
  if (length > 1) {
    x /= length;
    y /= length;
  }
  return CGPointMake(x, y);
}

- (void)publish {
  CGPoint left = CGPointZero, right = CGPointZero;
  if (_leftTouch) {
    left = Deflection(_leftOrigin, [_leftTouch locationInView:self], _stickRadius);
    [self showStickAt:_leftOrigin
                 knob:CGPointMake(_leftOrigin.x + left.x * _stickRadius,
                                  _leftOrigin.y - left.y * _stickRadius)];
  }
  if (_rightTouch) {
    right = Deflection(_rightOrigin, [_rightTouch locationInView:self], _cameraRadius);
  }
  [self publishWithLeft:left right:right];
}

- (void)touchesBegan:(NSSet<UITouch*>*)touches withEvent:(UIEvent*)event {
  for (UITouch* touch in touches) {
    const CGPoint point = [touch locationInView:self];
    Control* hit = nullptr;
    CGFloat nearest = 0;
    for (Control& control : _controls) {
      const CGFloat distance = std::hypot(point.x - control.center.x, point.y - control.center.y);
      if (distance <= control.radius_points * 1.2 && (!hit || distance < nearest)) {
        hit = &control;
        nearest = distance;
      }
    }
    if (hit) {
      if (hit->kind == Kind::kMenu) {
        if (_menu) _menu();
        continue;
      }
      hit->touch = touch;
      hit->layer.opacity = kHeldOpacity;
    } else if (point.x < CGRectGetMidX(self.bounds)) {
      if (!_leftTouch) {
        _leftTouch = touch;
        _leftOrigin = point;
      }
    } else if (!_rightTouch) {
      _rightTouch = touch;
      _rightOrigin = point;
    }
  }
  [self publish];
}

- (void)touchesMoved:(NSSet<UITouch*>*)touches withEvent:(UIEvent*)event {
  [self publish];
}

- (void)endTouches:(NSSet<UITouch*>*)touches {
  for (UITouch* touch in touches) {
    for (Control& control : _controls) {
      if (control.touch != touch) continue;
      control.touch = nil;
      control.layer.opacity = kIdleOpacity;
    }
    if (touch == _leftTouch) {
      _leftTouch = nil;
      [self showStickAt:_stickRest knob:_stickRest];
    }
    if (touch == _rightTouch) _rightTouch = nil;
  }
  [self publish];
}

- (void)touchesEnded:(NSSet<UITouch*>*)touches withEvent:(UIEvent*)event {
  [self endTouches:touches];
}

- (void)touchesCancelled:(NSSet<UITouch*>*)touches withEvent:(UIEvent*)event {
  [self endTouches:touches];
}

@end

namespace tdu2::ios {

// mode: 0 off, 1 always, 2 hidden while a game controller is connected. UI thread only.
void InstallTouchControls(int mode, std::function<void()> on_menu,
                          std::function<void(const char*)> log) {
  g_log = std::move(log);
  if (mode == 0) return;
  UIWindow* window = nil;
  for (UIScene* scene in UIApplication.sharedApplication.connectedScenes) {
    if (![scene isKindOfClass:[UIWindowScene class]]) continue;
    for (UIWindow* candidate in static_cast<UIWindowScene*>(scene).windows) {
      if (candidate.isKeyWindow || !window) window = candidate;
    }
  }
  UIView* game_view = FindGameView();
  UIView* root = game_view ? (game_view.superview ?: game_view)
                           : (window.rootViewController.view ?: window);
  if (!root) {
    if (g_log) g_log("touch controls: no window to put them in");
    return;
  }
  for (UIView* subview in root.subviews) {
    if ([subview isKindOfClass:[Tdu2TouchView class]]) return;
  }
  Tdu2TouchView* view = [[Tdu2TouchView alloc] initWithFrame:root.bounds
                                                        mode:mode
                                                        menu:std::move(on_menu)];
  [root addSubview:view];
  if (g_log) {
    g_log([NSString stringWithFormat:@"touch controls installed in a %.0fx%.0f view (%lu views "
                                     @"beside them, the game's view %s)",
                                     root.bounds.size.width, root.bounds.size.height,
                                     static_cast<unsigned long>(root.subviews.count - 1),
                                     game_view ? "found" : "not there yet"]
              .UTF8String);
  }
}

}  // namespace tdu2::ios
