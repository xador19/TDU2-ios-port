# A one-file iOS app with TDU2's app ID and entitlements, so Xcode's
# automatic signing creates the provisioning profile ios/build.sh signs the
# real app with (only Xcode can create one). Nothing here is installed.

cmake_minimum_required(VERSION 3.25)
project(tdu2_signing LANGUAGES C OBJC)

add_executable(Tdu2Signing MACOSX_BUNDLE main.m)
set_target_properties(Tdu2Signing PROPERTIES
    MACOSX_BUNDLE_GUI_IDENTIFIER "${TDU2_IOS_BUNDLE_ID}"
    XCODE_ATTRIBUTE_PRODUCT_BUNDLE_IDENTIFIER "${TDU2_IOS_BUNDLE_ID}"
    XCODE_ATTRIBUTE_DEVELOPMENT_TEAM "${TDU2_IOS_TEAM}"
    XCODE_ATTRIBUTE_CODE_SIGN_STYLE Automatic
    XCODE_ATTRIBUTE_CODE_SIGN_IDENTITY "Apple Development"
    XCODE_ATTRIBUTE_CODE_SIGN_ENTITLEMENTS "${TDU2_IOS_ENTITLEMENTS}"
    XCODE_ATTRIBUTE_TARGETED_DEVICE_FAMILY "1,2")
target_link_libraries(Tdu2Signing PRIVATE "-framework UIKit" "-framework Foundation")
