// swift-tools-version: 6.0

import Foundation
import PackageDescription

// React Native 0.87+ points at this manifest through a symlink under the app.
// Resolve it so the sibling node_modules paths below are the real ones.
let packageRoot = URL(fileURLWithPath: Context.packageDirectory)
  .resolvingSymlinksInPath().path

let binariesPath = [
  "../react-native-skia-apple-ios", // consumer: sibling in node_modules
  "node_modules/react-native-skia-apple-ios", // this repo
  "example/node_modules/react-native-skia-apple-ios",
]
.map { "\(packageRoot)/\($0)" }
.first { FileManager.default.fileExists(atPath: "\($0)/Package.swift") }

guard let binariesPath else {
  fatalError(
    """
    react-native-skia-apple-ios was not found next to this package. \
    Install @shopify/react-native-skia so its Skia binaries are present.
    """)
}

let package = Package(
  name: "SkiaImageResize",
  platforms: [.iOS("15.1")],
  products: [
    .library(name: "SkiaImageResize", targets: ["SkiaImageResize"]),
  ],
  dependencies: [
    .package(name: "ReactNative", path: "../../../../xcframeworks"),
    .package(name: "React-GeneratedCode", path: "../../../ios"),
    .package(path: binariesPath),
  ],
  targets: [
    .target(
      name: "SkiaImageResize",
      dependencies: [
        .product(name: "ReactHeaders", package: "ReactNative"),
        .product(name: "ReactNativeHeaders", package: "ReactNative"),
        .product(name: "ReactNativeDependenciesHeaders", package: "ReactNative"),
        .product(name: "ReactAppHeaders", package: "React-GeneratedCode"),
        // Same prebuilt libskia that @shopify/react-native-skia links.
        // Depending on the binary target lets the linker keep one copy.
        .product(
          name: "react-native-skia-apple-ios",
          package: "react-native-skia-apple-ios"),
      ],
      path: ".",
      exclude: ["example", "node_modules", "android", "host", "scripts"].filter {
        FileManager.default.fileExists(atPath: "\(Context.packageDirectory)/\($0)")
      },
      sources: ["ios", "cpp"],
      publicHeadersPath: "ios/include",
      cxxSettings: [
        .headerSearchPath("cpp"),
        .headerSearchPath("cpp/resize"),
        // Headers ship in @shopify/react-native-skia, beside this package.
        .headerSearchPath("../@shopify/react-native-skia/cpp/skia"),
        .headerSearchPath("node_modules/@shopify/react-native-skia/cpp/skia"),
        .headerSearchPath("example/node_modules/@shopify/react-native-skia/cpp/skia"),
        .define("SK_RELEASE", to: "1"),
        .define("SK_GANESH", to: "1"),
        .define("SK_METAL", to: "1"),
        .define("DEBUG", .when(configuration: .debug)),
        .define("NDEBUG", .when(configuration: .release)),
      ]
    ),
  ],
  cxxLanguageStandard: .cxx20
)
