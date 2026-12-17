import os

from conan import ConanFile
from conan.errors import ConanInvalidConfiguration
from conan.tools.env import Environment
from conan.tools.files import chdir, copy
from conan.tools.layout import basic_layout


class AwgProbe(ConanFile):
    name = "awg-probe"
    version = "1.0.2"
    package_type = "application"
    settings = "os", "arch"
    exports_sources = "go.mod", "go.sum", "*.go"
    generators = "VirtualBuildEnv"

    def layout(self):
        basic_layout(self)

    def validate(self):
        if self.settings.os != "Windows" or str(self.settings.arch) not in ("x86_64", "armv8", "x86"):
            raise ConanInvalidConfiguration("The background checker requires Windows x86, x64 or arm64")

    def build_requirements(self):
        self.tool_requires("go/1.27.1")

    def build(self):
        env = Environment()
        env.define("GOOS", "windows")
        env.define("GOARCH", {"x86_64": "amd64", "armv8": "arm64", "x86": "386"}[str(self.settings.arch)])
        env.define("CGO_ENABLED", "0")
        executable = os.path.join(self.build_folder, "amneziawg-probe.exe")
        with env.vars(self).apply(), chdir(self, self.source_folder):
            self.run(f'go build -buildvcs=false -mod=readonly -trimpath -ldflags="-H=windowsgui -s -w" -o "{executable}" .')

    def package(self):
        copy(self, "amneziawg-probe.exe", src=self.build_folder, dst=os.path.join(self.package_folder, "bin"))

    def package_info(self):
        self.cpp_info.exe = True
        self.cpp_info.location = os.path.join(self.package_folder, "bin", "amneziawg-probe.exe")
        self.cpp_info.set_property("cmake_target_name", "amnezia::awg-probe")
