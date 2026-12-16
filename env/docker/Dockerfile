# ==============================================================================
# Linux SysLab — 3-Stage All-in-One Environment Dockerfile
#
# Builds BOTH the Host dev container AND the QEMU x86_64 target VM image
# (with stock Debian 12 Linux kernel featuring BTF/eBPF, ftrace, perf, 9p,
#  virtio, systemd, gdbserver, tcpdump, and Perfetto) in a single build.
#
# Build args:
#   APT_MIRROR=cn      (default, BFSU HTTPS mirror — fast in mainland China)
#   APT_MIRROR=global  (official Debian/Ubuntu mirrors — fast overseas)
# ==============================================================================

ARG APT_MIRROR=cn

# ── Stage 1: QEMU x86_64 Guest RootFS (Debian 12 + Stock Kernel) ──────────────
FROM debian:bookworm-slim AS guest-rootfs

ARG APT_MIRROR
ENV DEBIAN_FRONTEND=noninteractive
ENV TZ=Asia/Shanghai

RUN printf '%s\n' \
      'Acquire::ForceIPv4 "true";' \
      'Acquire::http::Pipeline-Depth "0";' \
      'Acquire::https::Pipeline-Depth "0";' \
      'Acquire::http::Timeout "25";' \
      'Acquire::https::Timeout "25";' \
      'Acquire::Retries "3";' \
      > /etc/apt/apt.conf.d/99network \
    && rm -f /etc/apt/sources.list /etc/apt/sources.list.d/* \
    && if [ "$APT_MIRROR" = "cn" ]; then \
         printf 'deb http://mirrors.bfsu.edu.cn/debian/ bookworm main\n' > /etc/apt/sources.list; \
       else \
         printf 'deb http://deb.debian.org/debian/ bookworm main\n' > /etc/apt/sources.list; \
       fi \
    && apt-get update \
    && apt-get install -y --no-install-recommends ca-certificates \
    && rm -rf /var/lib/apt/lists/* \
    && if [ "$APT_MIRROR" = "cn" ]; then \
         printf '%s\n' \
           'deb https://mirrors.bfsu.edu.cn/debian/ bookworm main contrib non-free non-free-firmware' \
           'deb https://mirrors.bfsu.edu.cn/debian/ bookworm-updates main contrib non-free non-free-firmware' \
           'deb https://mirrors.bfsu.edu.cn/debian-security bookworm-security main contrib non-free non-free-firmware' \
           > /etc/apt/sources.list; \
       else \
         printf '%s\n' \
           'deb https://deb.debian.org/debian/ bookworm main contrib non-free non-free-firmware' \
           'deb https://deb.debian.org/debian/ bookworm-updates main contrib non-free non-free-firmware' \
           'deb https://security.debian.org/debian-security bookworm-security main contrib non-free non-free-firmware' \
           > /etc/apt/sources.list; \
       fi

# Pre-configure initramfs-tools modules so virtio-blk + 9p + virtio-net are guaranteed in initrd
RUN mkdir -p /etc/initramfs-tools/conf.d && echo "RESUME=none" > /etc/initramfs-tools/conf.d/resume \
    && printf '%s\n' virtio_pci virtio_blk virtio_net 9p 9pnet 9pnet_virtio ext4 >> /etc/initramfs-tools/modules

# Install stock Debian 6.1 kernel (with BTF, ftrace, perf_events, netem) + full tracing & debug suite
RUN apt-get update \
    && apt-get install -y --no-install-recommends \
       linux-image-amd64 initramfs-tools \
       systemd systemd-sysv udev dbus kmod \
       openssh-server openssh-client \
       iproute2 iputils-ping dnsutils net-tools ethtool iptables tcpdump netcat-openbsd socat \
       linux-perf trace-cmd bpftrace \
       gdbserver strace ltrace \
       procps psmisc sysstat lsof htop iotop file xxd vim-tiny curl python3 jq less sudo \
    && rm -rf /var/lib/apt/lists/*

# Install Perfetto CLI (tracebox = traced + traced_probes + perfetto all-in-one, plus trace_processor)
RUN mkdir -p /opt/perfetto \
    && (curl -fsSL --max-time 20 https://get.perfetto.dev/tracebox -o /opt/perfetto/tracebox \
        && curl -fsSL --max-time 20 https://get.perfetto.dev/trace_processor -o /opt/perfetto/trace_processor \
        && chmod +x /opt/perfetto/tracebox /opt/perfetto/trace_processor \
        && ln -sf /opt/perfetto/tracebox /usr/local/bin/tracebox \
        && ln -sf /opt/perfetto/trace_processor /usr/local/bin/trace_processor \
        && /opt/perfetto/tracebox --version || true)

# Generate a unique SSH keypair for Host <-> Guest passwordless access
RUN mkdir -p /opt/lab-vm-keys /root/.ssh /mnt/lab /run/sshd \
    && ssh-keygen -t ed25519 -N "" -f /opt/lab-vm-keys/lab_vm_ed25519 -C "linux-sys-lab-vm" >/dev/null \
    && cp /opt/lab-vm-keys/lab_vm_ed25519.pub /root/.ssh/authorized_keys \
    && chmod 700 /root/.ssh && chmod 600 /root/.ssh/authorized_keys /opt/lab-vm-keys/lab_vm_ed25519 \
    && echo "root:lab" | chpasswd \
    && sed -i 's/^#\?PermitRootLogin.*/PermitRootLogin yes/' /etc/ssh/sshd_config \
    && sed -i 's/^#\?PasswordAuthentication.*/PasswordAuthentication yes/' /etc/ssh/sshd_config \
    && sed -i 's/^#\?PubkeyAuthentication.*/PubkeyAuthentication yes/' /etc/ssh/sshd_config \
    && echo 'UseDNS no' >> /etc/ssh/sshd_config \
    && ssh-keygen -A \
    && systemctl enable ssh systemd-networkd

# Configure DHCP networking, 9P shared dir, tracefs/debugfs, sysctl, serial autologin
RUN mkdir -p /etc/systemd/network /etc/systemd/system/serial-getty@ttyS0.service.d /etc/sysctl.d \
    && printf '%s\n' '[Match]' 'Name=e*' '[Network]' 'DHCP=yes' \
       > /etc/systemd/network/20-wired.network \
    && printf '%s\n' \
       'hostshare /mnt/lab 9p trans=virtio,version=9p2000.L,msize=104857600,nofail 0 0' \
       'tracefs /sys/kernel/tracing tracefs defaults 0 0' \
       'debugfs /sys/kernel/debug debugfs defaults 0 0' \
       > /etc/fstab \
    && printf '%s\n' \
       'kernel.perf_event_paranoid = -1' \
       'kernel.kptr_restrict = 0' \
       'kernel.unprivileged_bpf_disabled = 0' \
       > /etc/sysctl.d/99-syslab.conf \
    && printf '%s\n' \
       '[Service]' \
       'ExecStart=' \
       'ExecStart=-/sbin/agetty -o '\''-p -f -- \\u'\'' --keep-baud 115200,38400,9600 --autologin root %I $TERM' \
       > /etc/systemd/system/serial-getty@ttyS0.service.d/autologin.conf \
    && rm -f /etc/systemd/system/multi-user.target.wants/systemd-resolved.service \
    && printf '%s\n' \
       'export PATH="/opt/perfetto:/usr/local/bin:/usr/sbin:/sbin:$PATH"' \
       'alias ll="ls -la"' \
       'cd /mnt/lab 2>/dev/null || true' \
       >> /root/.bashrc

# ── Stage 2: Pack Guest RootFS into Compressed base.qcow2 (Unprivileged!) ────
FROM ubuntu:22.04 AS vm-packer

ARG APT_MIRROR
ENV DEBIAN_FRONTEND=noninteractive

RUN printf '%s\n' \
      'Acquire::ForceIPv4 "true";' \
      'Acquire::http::Pipeline-Depth "0";' \
      'Acquire::https::Pipeline-Depth "0";' \
      'Acquire::Retries "3";' \
      > /etc/apt/apt.conf.d/99network \
    && if [ "$APT_MIRROR" = "cn" ]; then \
         printf 'deb http://mirrors.bfsu.edu.cn/ubuntu/ jammy main universe\n' > /etc/apt/sources.list; \
       fi \
    && apt-get update \
    && apt-get install -y --no-install-recommends e2fsprogs qemu-utils \
    && rm -rf /var/lib/apt/lists/*

COPY --from=guest-rootfs / /tmp/guest-root

RUN set -eu \
    && mkdir -p /out/x86_64 /out/keys \
    && cp /tmp/guest-root/boot/vmlinuz-* /out/x86_64/vmlinuz \
    && cp /tmp/guest-root/boot/initrd.img-* /out/x86_64/initrd.img \
    && cp /tmp/guest-root/opt/lab-vm-keys/lab_vm_ed25519* /out/keys/ \
    && rm -rf /tmp/guest-root/opt/lab-vm-keys /tmp/guest-root/.dockerenv \
    && echo "syslab-x86" > /tmp/guest-root/etc/hostname \
    && printf '127.0.0.1 localhost syslab-x86\n' > /tmp/guest-root/etc/hosts \
    && printf 'nameserver 10.0.2.3\nnameserver 223.5.5.5\n' > /tmp/guest-root/etc/resolv.conf \
    && mkdir -p /tmp/guest-root/mnt/lab /tmp/guest-root/sys/kernel/tracing /tmp/guest-root/sys/kernel/debug \
    && mke2fs -q -t ext4 -L syslab-root -d /tmp/guest-root /tmp/rootfs.ext4 4G \
    && rm -rf /tmp/guest-root \
    && qemu-img convert -f raw -O qcow2 -c /tmp/rootfs.ext4 /out/x86_64/base.qcow2 \
    && rm -f /tmp/rootfs.ext4

# ── Stage 3: Final All-in-One Host Container (Ubuntu 22.04 + QEMU + Seed) ────
FROM ubuntu:22.04 AS lab

ARG APT_MIRROR
ENV DEBIAN_FRONTEND=noninteractive
ENV TZ=Asia/Shanghai

RUN printf '%s\n' \
      'Acquire::ForceIPv4 "true";' \
      'Acquire::http::Pipeline-Depth "0";' \
      'Acquire::https::Pipeline-Depth "0";' \
      'Acquire::http::Timeout "25";' \
      'Acquire::https::Timeout "25";' \
      'Acquire::Retries "3";' \
      > /etc/apt/apt.conf.d/99network \
    && if [ "$APT_MIRROR" = "cn" ]; then \
         printf 'deb http://mirrors.bfsu.edu.cn/ubuntu/ jammy main\n' > /etc/apt/sources.list; \
       else \
         printf 'deb http://archive.ubuntu.com/ubuntu/ jammy main\n' > /etc/apt/sources.list; \
       fi \
    && apt-get update \
    && apt-get install -y --no-install-recommends ca-certificates tzdata \
    && rm -rf /var/lib/apt/lists/* \
    && if [ "$APT_MIRROR" = "cn" ]; then \
         printf '%s\n' \
           'deb https://mirrors.bfsu.edu.cn/ubuntu/ jammy main restricted universe multiverse' \
           'deb https://mirrors.bfsu.edu.cn/ubuntu/ jammy-updates main restricted universe multiverse' \
           'deb https://mirrors.bfsu.edu.cn/ubuntu/ jammy-backports main restricted universe multiverse' \
           'deb https://mirrors.bfsu.edu.cn/ubuntu/ jammy-security main restricted universe multiverse' \
           > /etc/apt/sources.list; \
       else \
         printf '%s\n' \
           'deb https://archive.ubuntu.com/ubuntu/ jammy main restricted universe multiverse' \
           'deb https://archive.ubuntu.com/ubuntu/ jammy-updates main restricted universe multiverse' \
           'deb https://archive.ubuntu.com/ubuntu/ jammy-backports main restricted universe multiverse' \
           'deb https://security.ubuntu.com/ubuntu/ jammy-security main restricted universe multiverse' \
           > /etc/apt/sources.list; \
       fi

RUN apt-get update \
    && apt-get install -y --no-install-recommends \
       build-essential gcc g++ clang clangd bear gdb gdb-multiarch \
       cmake ninja-build make pkg-config git \
       valgrind strace ltrace binutils file elfutils patchelf \
       protobuf-compiler libprotobuf-dev \
       gcc-aarch64-linux-gnu g++-aarch64-linux-gnu device-tree-compiler \
       qemu-system-x86 qemu-system-arm qemu-utils \
       busybox-static cpio e2fsprogs \
       tcpdump iproute2 iputils-ping net-tools dnsutils \
       curl wget vim nano tmux ripgrep jq xxd htop lsof psmisc procps tree \
       sudo openssh-server openssh-client python3 python3-pip \
    && rm -rf /var/lib/apt/lists/*

# Configure SSH (default root password 'syslab' — change or mount your own SSH key)
RUN mkdir -p /run/sshd /root/.ssh \
    && echo "root:syslab" | chpasswd \
    && sed -i 's/^#\?PermitRootLogin.*/PermitRootLogin yes/' /etc/ssh/sshd_config \
    && sed -i 's/^#\?PasswordAuthentication.*/PasswordAuthentication yes/' /etc/ssh/sshd_config \
    && sed -i 's/^#\?PubkeyAuthentication.*/PubkeyAuthentication yes/' /etc/ssh/sshd_config \
    && echo 'UseDNS no' >> /etc/ssh/sshd_config \
    && ssh-keygen -A

# Bake in QEMU target seed assets (auto-copied into /opt/lab-vm volume on first start)
COPY --from=vm-packer /out /opt/lab-vm-seed
COPY env/qemu/scripts/lab-vm /usr/local/bin/lab-vm
COPY env/docker/entrypoint.sh /usr/local/bin/entrypoint.sh
RUN sed -i 's/\r$//' /usr/local/bin/lab-vm /usr/local/bin/entrypoint.sh \
    && chmod +x /usr/local/bin/lab-vm /usr/local/bin/entrypoint.sh \
    && printf '%s\n' \
       '' \
       '# Linux SysLab' \
       'alias ll="ls -la"' \
       'alias gdb="gdb -q"' \
       >> /root/.bashrc

WORKDIR /workspace/linux-sys-lab
EXPOSE 22

ENTRYPOINT ["/usr/local/bin/entrypoint.sh"]
CMD ["sleep", "infinity"]
