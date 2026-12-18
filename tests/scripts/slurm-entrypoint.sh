#!/bin/sh
set -eu

mkdir -p /run/munge /run/slurm /run/sshd /tmp/slurm-cgroup /var/spool/slurmctld /var/spool/slurmd /var/log/slurm /shared
chown -R munge:munge /run/munge /var/log/munge /var/lib/munge
chown -R slurm:slurm /run/slurm /var/spool/slurmctld /var/spool/slurmd /var/log/slurm
chown hpcuser:hpcuser /shared

# Start MUNGE authentication daemon.
su -s /bin/sh munge -c '/usr/sbin/munged --force'

# Start OpenSSH server for mpirun multi-node launches.
/usr/sbin/sshd

# Start Slurm controller only on the controller/worker node.
if [ "${SLURM_ROLE:-worker}" = "controller" ]; then
  /usr/sbin/slurmctld
fi

# Run slurmd in the foreground so Docker tracks container health directly.
exec /usr/sbin/slurmd -D -N "$(hostname -s)"
