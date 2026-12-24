# Packs the ready-made tree (its own Qt included), so one package serves Fedora, RHEL 10 and openSUSE.
Name:           openstudio
Version:        %{ver}
Release:        1
Summary:        Digital audio workstation
License:        GPL-3.0-or-later
URL:            https://github.com/GeesmoKoK/openstudio
AutoReqProv:    no
Requires:       hicolor-icon-theme %{needs}
%global debug_package %{nil}
%global __os_install_post %{nil}
%global _build_id_links none

%description
Records, edits and mixes audio and MIDI, hosts VST3 plug-ins, and reads and writes .song sessions.

%install
mkdir -p %{buildroot}/opt %{buildroot}/usr/bin %{buildroot}/usr/share/applications %{buildroot}/usr/share/icons/hicolor/256x256/apps
cp -a %{tree} %{buildroot}/opt/openstudio
echo rpm > %{buildroot}/opt/openstudio/package-type
ln -s /opt/openstudio/bin/openstudio %{buildroot}/usr/bin/openstudio
cp %{src}/packaging/linux/openstudio.desktop %{buildroot}/usr/share/applications/
cp %{src}/packaging/icon.png %{buildroot}/usr/share/icons/hicolor/256x256/apps/openstudio.png

%files
/opt/openstudio
/usr/bin/openstudio
/usr/share/applications/openstudio.desktop
/usr/share/icons/hicolor/256x256/apps/openstudio.png
