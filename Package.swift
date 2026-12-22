// swift-tools-version: 6.0

import Foundation
import PackageDescription

// React Native 0.87+ points at this manifest through a symlink under the app.
// Resolve it so the sibling node_modules paths below are the real ones.
let packageRoot = URL(fileURLWithPath: Context.packageDirectory)
  .resolvingSymlinksInPath().path

func firstExisting(_ candidates: [String], containing file: String) -> String? {
  candidates
    .map { URL(fileURLWithPath: $0).resolvingSymlinksInPath().path }
    .first { FileManager.default.fileExists(atPath: "\($0)/\(file)") }
}

// The Skia headers this library compiles against.
let skiaPath = firstExisting(
  [
    "\(packageRoot)/../@shopify/react-native-skia", // consumer: sibling in node_modules
    // This repo: the copy the example app links comes first, because SwiftPM
    // allows one location per package.
    "\(packageRoot)/example/node_modules/@shopify/react-native-skia",
    "\(packageRoot)/node_modules/@shopify/react-native-skia",
  ], containing: "cpp/skia/include/core/SkBitmap.h")

guard let skiaPath else {
  fatalError(
    """
    @shopify/react-native-skia was not found next to react-native-skia-image-resize. \
    It ships the Skia headers this package compiles against.
    """)
}

// The binaries react-native-skia itself links, found the way it finds them.
let binariesPath = firstExisting(
  ["\(skiaPath)/../../react-native-skia-apple-ios"], containing: "Package.swift")

guard let binariesPath else {
  fatalError(
    """
    react-native-skia-apple-ios was not found next to @shopify/react-native-skia. \
    It ships the prebuilt Skia binaries this package links. Reinstall \
    dependencies without --omit=optional, on macOS.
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
        // The Skia headers are in another package, and SwiftPM rejects a
        // .headerSearchPath outside this one. Unsafe flags are allowed because
        // React Native references this package by local path.
        .unsafeFlags(["-I\(skiaPath)/cpp/skia"]),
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
