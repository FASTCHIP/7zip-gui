#!/busybox sh
export PATH=/usr/bin:/usr/sbin:/bin:/sbin HOME=/root LANG=C.UTF-8
/busybox mount -t devtmpfs devtmpfs /dev
exec >/dev/console 2>&1
/busybox mount -t proc proc /proc
/busybox mount -t sysfs sys /sys
trap 'echo END_GUEST; /busybox poweroff -f' EXIT
set -e
echo BOOT_1_1_0_DEV
/busybox uname -a
/busybox mount -t tmpfs -o size=1400m tmpfs /os
/busybox mkdir -p /os/dev /os/proc /os/sys
for i in dev proc sys;do /busybox mount --bind /$i /os/$i;done
rpm --root /os --initdb
rpm --root /os --import /key
rpm --root /os -i /base/*.rpm
/busybox chroot /os /bin/bash -ec 'cat /etc/os-release; rpm -qa | wc -l; ! rpm -qa | grep -E "^(7zip|qt5-|python3)" || exit 1'
echo CLEAN_BASE_READY
rpm --root /os -U /deps/*.rpm
cp /archive.rpm /os/tmp/archive.rpm
cp /tree.7z /os/tmp/tree.7z
/busybox chroot /os /bin/bash -ec 'cd /tmp; if rpm -qa | grep -E "^(7zip|qt5-|python3)"; then exit 1; fi; rpm -iv archive.rpm; test "$(rpm -q --qf "%{VERSION}-%{RELEASE}" z-zip)" = 1.4.0-1.red80; rpm -V z-zip; rpm -q z-zip; df -h /tmp; QT_QPA_PLATFORM=offscreen timeout 40 /usr/bin/z-zip extract-here /tmp/tree.7z; sha256sum folder/sub/*; test "$(cat folder/sub/*)" = hello; test -s /usr/libexec/z-zip/bin/7zCon-windows.sfx; test -s /usr/libexec/z-zip/bin/7zGui-linux.sfx; printf "%s\n" "{\"op\":\"add\",\"sfx\":\"linux\",\"name\":\"demo.run\",\"paths\":[\"/tmp/folder\"],\"dest\":\"/tmp\"}" | timeout 50 /usr/libexec/z-zip/bin/worker; test -x /tmp/demo.run; timeout 35 /tmp/demo.run x -y -o/tmp/check; test "$(cat check/folder/sub/*)" = hello; printf \"%s\\n\" \"{\\\"op\\\":\\\"add\\\",\\\"sfx\\\":\\\"linux-gui\\\",\\\"name\\\":\\\"demo-gui.run\\\",\\\"paths\\\":[\\\"/tmp/folder\\\"],\\\"dest\\\":\\\"/tmp\\\"}\" | timeout 60 /usr/libexec/z-zip/bin/worker; test -x /tmp/demo-gui.run; timeout 40 /tmp/demo-gui.run --extract-to /tmp/checkgui; test \"$(cat checkgui/folder/sub/*)\" = hello; echo CLEAN_SFX_PASS; rpm -e z-zip; test ! -e /usr/bin/z-zip; echo CLEAN_BOOT_PASS'
