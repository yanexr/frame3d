class Frame3d < Formula
  desc "Headless high-throughput 3D model renderer, converter, and metadata inspector"
  homepage "https://github.com/yanexr/frame3d"
  version "2.0.0"
  license "MIT"

  on_macos do
    url "https://github.com/yanexr/frame3d/releases/download/v#{version}/frame3d-macos-arm64.tar.gz"
    sha256 "REPLACE_WITH_MACOS_SHA256"
  end

  on_linux do
    on_intel do
      url "https://github.com/yanexr/frame3d/releases/download/v#{version}/frame3d-linux-x64.tar.gz"
      sha256 "REPLACE_WITH_LINUX_X64_SHA256"
    end
    on_arm do
      url "https://github.com/yanexr/frame3d/releases/download/v#{version}/frame3d-linux-arm64.tar.gz"
      sha256 "REPLACE_WITH_LINUX_ARM64_SHA256"
    end
  end

  def install
    bin.install "bin/frame3d"
    lib.install Dir["lib/*"]
    include.install "include/frame3d"
    (share/"frame3d").install Dir["share/frame3d/*"]
  end

  test do
    assert_match version.to_s, shell_output("#{bin}/frame3d --version")
    output = shell_output("#{bin}/frame3d presets --json")
    assert_match "gallery", output
  end
end
