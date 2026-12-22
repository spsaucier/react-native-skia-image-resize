require "json"

package = JSON.parse(File.read(File.join(__dir__, "package.json")))

# Resolve a node package the same way Node would, walking from this pod.
resolve_node_package = lambda do |name, base_dir|
  script = "process.stdout.write(require('path').dirname(require.resolve('#{name}/package.json')))"
  dir = Dir.chdir(base_dir) { `node -e "#{script}" 2>/dev/null`.strip }
  dir.empty? ? nil : dir
end

skia_pkg = resolve_node_package.call("@shopify/react-native-skia", __dir__)
if skia_pkg.nil?
  raise "react-native-skia-image-resize: @shopify/react-native-skia is not installed. " \
        "It ships the Skia headers and, through its own dependencies, the Skia binaries this library links."
end

use_graphite = File.exist?(File.join(skia_pkg, "libs", ".graphite"))
apple_pkg_name = use_graphite ? "react-native-skia-graphite-apple-ios" : "react-native-skia-apple-ios"
apple_pkg = resolve_node_package.call(apple_pkg_name, __dir__)
if apple_pkg.nil?
  raise "react-native-skia-image-resize: #{apple_pkg_name} is not installed. " \
        "Install @shopify/react-native-skia so that package is present."
end

skia_xcframework = File.join(apple_pkg, "libs", "libskia.xcframework")
unless File.exist?(skia_xcframework)
  raise "react-native-skia-image-resize: libskia.xcframework not found in #{apple_pkg_name}."
end

preprocessor_defs = use_graphite ?
  "$(inherited) SK_RELEASE=1 SK_GRAPHITE=1" :
  "$(inherited) SK_RELEASE=1 SK_GANESH=1 SK_METAL=1"

Pod::Spec.new do |s|
  s.name         = "SkiaImageResize"
  s.version      = package["version"]
  s.summary      = package["description"]
  s.homepage     = package["homepage"]
  s.license      = package["license"]
  s.authors      = package["author"]

  s.platforms    = { :ios => "15.1" }
  s.source       = { :git => "https://github.com/spsaucier/react-native-skia-image-resize.git", :tag => "v#{s.version}" }

  s.source_files = "ios/**/*.{h,m,mm,swift}", "cpp/**/*.{hpp,cpp,c,h}"
  s.public_header_files = "ios/include/*.h"
  s.header_mappings_dir = "cpp"

  # react-native-skia vendors libskia.xcframework into the app. This pod
  # references Skia codec symbols and leaves them for the app link, so the
  # same xcframework is not vendored twice.
  s.dependency "react-native-skia"

  s.pod_target_xcconfig = {
    "GCC_PREPROCESSOR_DEFINITIONS" => preprocessor_defs,
    "CLANG_CXX_LANGUAGE_STANDARD" => "c++20",
    "HEADER_SEARCH_PATHS" => "\"$(PODS_TARGET_SRCROOT)/cpp\" \"$(PODS_TARGET_SRCROOT)/cpp/resize\" \"#{skia_pkg}/cpp/skia\"",
  }

  install_modules_dependencies(s)
end
