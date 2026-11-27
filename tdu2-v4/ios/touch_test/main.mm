// A stand-in app for looking at the on-screen controls (src/tdu2_ios_touch.mm) in the iOS
// Simulator without the game: a grey 16:9 picture where the game's would be, the controls over
// it, and the pad they report as text. ios/touch_test/build.sh builds and installs it.
#define TDU2_TOUCH_STATE_ONLY 1
#include "../../src/tdu2_touch.h"

#import <UIKit/UIKit.h>

#include <functional>

namespace tdu2::ios {
void InstallTouchControls(int mode, std::function<void()> on_menu,
                          std::function<void(const char*)> log);
}

static int g_menu_presses = 0;
static UIWindow* g_game_window = nil;

#import <QuartzCore/CAMetalLayer.h>
@interface MetalStandInView : UIView
@end
@implementation MetalStandInView
+ (Class)layerClass {
  return [CAMetalLayer class];
}
@end

@interface TestController : UIViewController
@end

@implementation TestController {
  UILabel* _label;
  UIView* _picture;
}
- (UIInterfaceOrientationMask)supportedInterfaceOrientations {
  return UIInterfaceOrientationMaskLandscape;
}
- (BOOL)prefersStatusBarHidden {
  return YES;
}
- (void)viewDidLoad {
  [super viewDidLoad];
  self.view.backgroundColor = UIColor.blackColor;
  _picture = [[UIView alloc] init];
  _picture.backgroundColor = [UIColor colorWithRed:0.25 green:0.42 blue:0.55 alpha:1];
  [self.view addSubview:_picture];
  _label = [[UILabel alloc] init];
  _label.textColor = UIColor.whiteColor;
  _label.numberOfLines = 0;
  _label.font = [UIFont monospacedSystemFontOfSize:13 weight:UIFontWeightRegular];
  [self.view addSubview:_label];
  CADisplayLink* link = [CADisplayLink displayLinkWithTarget:self selector:@selector(tick)];
  [link addToRunLoop:NSRunLoop.mainRunLoop forMode:NSRunLoopCommonModes];
}
- (void)viewDidLayoutSubviews {
  [super viewDidLayoutSubviews];
  const CGRect bounds = self.view.bounds;
  // 16:9, enlarged until a twentieth is off each side, as the game's picture is shown.
  const CGFloat width = bounds.size.width / 0.9, height = width * 9 / 16;
  _picture.frame = CGRectMake((bounds.size.width - width) / 2, (bounds.size.height - height) / 2,
                              width, height);
  _label.frame = CGRectMake(bounds.size.width * 0.3, bounds.size.height * 0.4,
                            bounds.size.width * 0.4, 90);
}
- (void)viewDidAppear:(BOOL)animated {
  [super viewDidAppear:animated];
  tdu2::ios::InstallTouchControls(1, [] { ++g_menu_presses; },
                                  [](const char* text) { NSLog(@"%s", text); });
  // As SDL does: the game's window, with a Metal view in it, appears a second later (this one
  // stands for its launch screen). The controls must move over there and stay on top.
  dispatch_after(dispatch_time(DISPATCH_TIME_NOW, NSEC_PER_SEC), dispatch_get_main_queue(), ^{
    UIWindowScene* scene = self.view.window.windowScene;
    UIWindow* game = [[UIWindow alloc] initWithWindowScene:scene];
    UIViewController* controller = [[UIViewController alloc] init];
    controller.view.backgroundColor = [UIColor colorWithRed:0.45 green:0.3 blue:0.2 alpha:1];
    game.rootViewController = controller;
    [game makeKeyAndVisible];
    MetalStandInView* metal = [[MetalStandInView alloc] initWithFrame:controller.view.bounds];
    metal.autoresizingMask = UIViewAutoresizingFlexibleWidth | UIViewAutoresizingFlexibleHeight;
    [controller.view addSubview:metal];
    g_game_window = game;
    self.view.window.hidden = YES;
  });
}
- (void)tick {
  const tdu2::touch::PadState& pad = tdu2::touch::Pad();
  _label.text = [NSString
      stringWithFormat:@"buttons %04X  LT %3d  RT %3d\nleft  %6d %6d\nright %6d %6d\nmenu %d",
                       pad.buttons.load(), pad.left_trigger.load(), pad.right_trigger.load(),
                       pad.left_x.load(), pad.left_y.load(), pad.right_x.load(),
                       pad.right_y.load(), g_menu_presses];
}
@end

// iOS 27 requires the scene life cycle.
@interface TestSceneDelegate : UIResponder <UIWindowSceneDelegate>
@property(nonatomic, strong) UIWindow* window;
@end

@implementation TestSceneDelegate
- (void)scene:(UIScene*)scene
    willConnectToSession:(UISceneSession*)session
                 options:(UISceneConnectionOptions*)options {
  self.window = [[UIWindow alloc] initWithWindowScene:static_cast<UIWindowScene*>(scene)];
  self.window.rootViewController = [[TestController alloc] init];
  [self.window makeKeyAndVisible];
}
@end

@interface TestDelegate : UIResponder <UIApplicationDelegate>
@end

@implementation TestDelegate
- (UISceneConfiguration*)application:(UIApplication*)application
    configurationForConnectingSceneSession:(UISceneSession*)session
                                   options:(UISceneConnectionOptions*)options {
  UISceneConfiguration* configuration =
      [[UISceneConfiguration alloc] initWithName:@"Default" sessionRole:session.role];
  configuration.delegateClass = [TestSceneDelegate class];
  return configuration;
}
@end

int main(int argc, char* argv[]) {
  @autoreleasepool {
    return UIApplicationMain(argc, argv, nil, NSStringFromClass([TestDelegate class]));
  }
}
