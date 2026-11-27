// Keeps the game in landscape on iOS (from Pinyon Shift's iOS port, src/platform/ios_screen.mm).
//
// The Info.plist allows only landscape, but iOS 26 and later can still turn an app (iPhone
// Duo's inner display, iPad): Control Center opened during a rotation left the game in a
// portrait window, its picture in a corner. So the app asks for landscape itself: SDL's
// orientation hint, which its view controller reports to UIKit, and a scene geometry request,
// again whenever the view turns portrait.

#include "tdu2_ios.h"

#import <QuartzCore/CAMetalLayer.h>
#import <UIKit/UIKit.h>



#include <algorithm>

#include <SDL3/SDL_hints.h>


#include <rex/cvar.h>
#include <rex/logging/macros.h>

REXCVAR_DEFINE_DOUBLE(tdu2_ios_display_scale, 2.0, "TDU2",
                      "iOS: pixels per point of the game's Metal view, so the size of the image "
                      "the upscale writes and iOS scales to the screen (2: about 1900x1340 on an "
                      "iPhone Duo's inner screen; 0: the screen's own, 3 there)");

namespace tdu2::ios {

namespace {

UIWindowScene* ActiveWindowScene() {
  for (UIScene* scene in UIApplication.sharedApplication.connectedScenes) {
    if ([scene isKindOfClass:[UIWindowScene class]] &&
        scene.activationState != UISceneActivationStateUnattached) {
      return static_cast<UIWindowScene*>(scene);
    }
  }
  return nil;
}

// The game's Metal view (SDL's), anywhere under `view`.
UIView* FindMetalView(UIView* view) {
  if ([view.layer isKindOfClass:[CAMetalLayer class]]) return view;
  for (UIView* subview in view.subviews) {
    if (UIView* found = FindMetalView(subview)) return found;
  }
  return nil;
}

// tdu2_ios_display_scale: SDL sizes the drawable as the view's bounds times its scale factor,
// and the presenter makes a new swapchain when the layer's size changes.
void ApplyDisplayScale(UIWindow* window) {
  UIView* view = FindMetalView(window);
  if (!view) return;
  const double setting = REXCVAR_GET(tdu2_ios_display_scale);
  const CGFloat scale = setting > 0 ? CGFloat(setting) : window.screen.nativeScale;
  if (view.contentScaleFactor == scale) return;
  view.contentScaleFactor = scale;
  [view setNeedsLayout];
  [view layoutIfNeeded];
  const CGSize size = view.bounds.size;
  REXLOG_INFO("iOS display scale {:.2f}: drawable {:.0f}x{:.0f}", double(scale),
              size.width * scale, size.height * scale);
}

const char* ThermalStateName(NSProcessInfoThermalState state) {
  switch (state) {
    case NSProcessInfoThermalStateNominal: return "nominal";
    case NSProcessInfoThermalStateFair: return "fair";
    case NSProcessInfoThermalStateSerious: return "serious";
    case NSProcessInfoThermalStateCritical: return "critical";
  }
  return "unknown";
}

// The device's thermal state in the log, once and at every change: iOS lowers the clocks as it
// rises (free roam fell from 60 to ~46 fps about 25 s in, with the same draws a frame).
void StartThermalLog() {
  static bool started = false;
  if (started) return;
  started = true;
  NSProcessInfo* info = NSProcessInfo.processInfo;
  REXLOG_INFO("iOS thermal state: {}{}", ThermalStateName(info.thermalState),
              info.lowPowerModeEnabled ? " (Low Power Mode)" : "");
  [NSNotificationCenter.defaultCenter
      addObserverForName:NSProcessInfoThermalStateDidChangeNotification
                  object:nil
                   queue:nil
              usingBlock:^(NSNotification*) {
                REXLOG_INFO("iOS thermal state: {}",
                            ThermalStateName(NSProcessInfo.processInfo.thermalState));
              }];
}

}  // namespace

double ScreenAspect() {
  const CGSize size = UIScreen.mainScreen.nativeBounds.size;
  const double low = std::min(size.width, size.height), high = std::max(size.width, size.height);
  return low > 0 ? high / low : 16.0 / 9.0;
}

void SetLandscapeHint() {
  SDL_SetHint(SDL_HINT_ORIENTATIONS, "LandscapeLeft LandscapeRight");
}

void KeepLandscape() {
  UIWindowScene* scene = ActiveWindowScene();
  if (!scene) {
    return;
  }
  UIWindow* window = scene.keyWindow ?: scene.windows.firstObject;
  StartThermalLog();
  ApplyDisplayScale(window);
  UIViewController* root = window.rootViewController;
  const CGSize size = (root.view ?: window).bounds.size;
  const bool portrait = size.height > size.width;
  static bool requested = false;
  if (requested && !portrait) {
    return;
  }
  requested = true;
  [root setNeedsUpdateOfSupportedInterfaceOrientations];
  UIWindowSceneGeometryPreferencesIOS* preferences = [[UIWindowSceneGeometryPreferencesIOS alloc]
      initWithInterfaceOrientations:UIInterfaceOrientationMaskLandscape];
  [scene requestGeometryUpdateWithPreferences:preferences
                                 errorHandler:^(NSError* error) {
                                   REXLOG_WARN("iOS refused landscape: {}",
                                               error.localizedDescription.UTF8String);
                                 }];
  if (portrait) {
    REXLOG_INFO("iOS turned the view portrait ({:.0f}x{:.0f}): asked for landscape", size.width,
                size.height);
  }
}

}  // namespace tdu2::ios
