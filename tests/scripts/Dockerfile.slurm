FROM ubuntu:24.04

ENV DEBIAN_FRONTEND=noninteractive

RUN apt-get update && apt-get install -y --no-install-recommends \
    slurm-wlm \
    slurm-wlm-basic-plugins \
    munge \
    openssh-server \
    openssh-client \
    openmpi-bin \
    libopenmpi-dev \
    g++ \
    gdb \
    ca-certificates \
    && rm -rf /var/lib/apt/lists/*

# Create shared non-root HPC user with identical UID/GID across both containers.
RUN groupadd -g 2000 hpcuser \
    && useradd -m -u 2000 -g 2000 -s /bin/bash hpcuser

# Generate container-local passwordless SSH keys for hpcuser (never committed to Git).
RUN mkdir -p /home/hpcuser/.ssh /run/sshd \
    && ssh-keygen -t ed25519 -N "" -f /home/hpcuser/.ssh/id_ed25519 \
    && cp /home/hpcuser/.ssh/id_ed25519.pub /home/hpcuser/.ssh/authorized_keys \
    && printf "Host slurm-node*\n  StrictHostKeyChecking no\n  UserKnownHostsFile /dev/null\n  LogLevel ERROR\n" \
       > /home/hpcuser/.ssh/config \
    && chown -R hpcuser:hpcuser /home/hpcuser/.ssh \
    && chmod 700 /home/hpcuser/.ssh \
    && chmod 600 /home/hpcuser/.ssh/id_ed25519 /home/hpcuser/.ssh/authorized_keys /home/hpcuser/.ssh/config \
    && sed -i 's/^#\?PermitRootLogin.*/PermitRootLogin no/' /etc/ssh/sshd_config \
    && sed -i 's/^#\?PubkeyAuthentication.*/PubkeyAuthentication yes/' /etc/ssh/sshd_config \
    && sed -i 's/^#\?PasswordAuthentication.*/PasswordAuthentication no/' /etc/ssh/sshd_config

# Generate a shared deterministic-per-build munge key baked into the local test image.
RUN mkdir -p /etc/munge /var/log/munge /var/lib/munge /run/munge \
    && dd if=/dev/urandom bs=1 count=1024 of=/etc/munge/munge.key \
    && chown -R munge:munge /etc/munge /var/log/munge /var/lib/munge /run/munge \
    && chmod 700 /etc/munge /var/log/munge /var/lib/munge \
    && chmod 755 /run/munge \
    && chmod 400 /etc/munge/munge.key

# Prepare Slurm spool, log, and runtime directories.
RUN mkdir -p /etc/slurm /var/spool/slurmctld /var/spool/slurmd /var/log/slurm /run/slurm /shared \
    && chown -R slurm:slurm /var/spool/slurmctld /var/spool/slurmd /var/log/slurm /run/slurm \
    && chown hpcuser:hpcuser /shared \
    && chmod 755 /var/spool/slurmctld /var/spool/slurmd /var/log/slurm /run/slurm /shared

COPY slurm.conf /etc/slurm/slurm.conf
COPY slurm-entrypoint.sh /usr/local/bin/slurm-entrypoint.sh
RUN printf "CgroupPlugin=cgroup/v1\nCgroupMountpoint=/tmp/slurm-cgroup\nConstrainCores=no\nConstrainRAMSpace=no\n" > /etc/slurm/cgroup.conf \
    && chmod 644 /etc/slurm/slurm.conf /etc/slurm/cgroup.conf \
    && chmod 755 /usr/local/bin/slurm-entrypoint.sh

ENTRYPOINT ["/usr/local/bin/slurm-entrypoint.sh"]
