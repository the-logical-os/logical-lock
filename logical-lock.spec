Name:           logical-lock
Version:        1.0.3
# ALWAYS change this index after rebuilding
Release:        1%{?dist}
Summary:        Material 3 Expressive GPU session locker for Wayland (ext-session-lock-v1)

License:        GPL-3.0-or-later

Source0:        %{name}-%{version}.tar.gz

BuildRequires:  cmake >= 3.20
BuildRequires:  gcc
BuildRequires:  gcc-c++
BuildRequires:  ninja-build
BuildRequires:  pkgconfig
BuildRequires:  pam-devel
BuildRequires:  wayland-devel
BuildRequires:  pkgconfig(wayland-protocols)
BuildRequires:  pkgconfig(wayland-client)
BuildRequires:  pkgconfig(wayland-egl)
BuildRequires:  pkgconfig(egl)
BuildRequires:  pkgconfig(glesv2)
BuildRequires:  pkgconfig(xkbcommon)
BuildRequires:  pkgconfig(cairo)
BuildRequires:  pkgconfig(pangocairo)
BuildRequires:  pkgconfig(gdk-pixbuf-2.0)
BuildRequires:  pkgconfig(librsvg-2.0)
BuildRequires:  logical-settings-devel
BuildRequires:  logical-ui-devel

Requires:       pam
Requires:       font(googlesansflex)

%description
Native C++20 lockscreen for Hyprland and other ext-session-lock-v1
compositors. Renders with EGL/OpenGL ES 3.0 (Dual-Kawase wallpaper blur,
SDF shape-morphing password field), authenticates through PAM on a worker
thread, and integrates with logical-settings via a Lockscreen page.

%prep
%autosetup

%build
%cmake -G Ninja
%cmake_build

%install
%cmake_install

%check
%ctest

%files
%license LICENSE
%doc README.md
%{_bindir}/%{name}
%config(noreplace) %{_sysconfdir}/pam.d/%{name}
%{_sysconfdir}/logical-settings.d/40-logical-lock.json
%{_libdir}/logical-settings/plugins/logical-lock-clock-picker.so

%changelog
* Sun Dec 27 2026 fb24m <hello@fb24m.ru> - 1.0.0-1
- Initial release of logical-lock
