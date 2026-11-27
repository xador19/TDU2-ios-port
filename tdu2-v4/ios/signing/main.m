// Never meant to run: this app exists so Xcode makes a provisioning profile
// (ios/signing/CMakeLists.txt).
#import <UIKit/UIKit.h>

int main(int argc, char* argv[]) {
  @autoreleasepool {
    return UIApplicationMain(argc, argv, nil, nil);
  }
}
