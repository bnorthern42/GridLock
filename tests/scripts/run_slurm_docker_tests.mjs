#!/usr/bin/env node
/**
 * Local-only 2-container Slurm + MPI Docker Compose test harness runner.
 *
 * Uses Node.js built-ins only (zero external npm dependencies) and is
 * explicitly skipped in CI environments (CI / GITHUB_ACTIONS).
 */

import { spawnSync } from 'node:child_process';
import fs from 'node:fs';
import path from 'node:path';
import { fileURLToPath } from 'node:url';

if (process.env.CI || process.env.GITHUB_ACTIONS) {
  console.log('run_slurm_docker_tests.mjs is local-only and skipped in CI');
  process.exit(0);
}

const SCRIPT_DIR = path.dirname(fileURLToPath(import.meta.url));
const COMPOSE_FILE = path.join(SCRIPT_DIR, 'docker-compose.slurm.yml');
const PROBE_SRC = path.join(SCRIPT_DIR, 'mpi_pingpong.cpp');
const PROJECT_NAME = 'gridlock-slurm-test';

function printUsage() {
  console.log(`Usage: node tests/scripts/run_slurm_docker_tests.mjs [options]

Options:
  --build       Force rebuild of the local Slurm/MPI Docker image
  --keep-up     Keep containers running after tests complete for manual debugging
  --down-only   Tear down containers and volumes and exit
  --help        Show this help message
`);
}

function parseArgs(argv) {
  const opts = { build: false, keepUp: false, downOnly: false };
  for (const arg of argv) {
    if (arg === '--build') {
      opts.build = true;
    } else if (arg === '--keep-up') {
      opts.keepUp = true;
    } else if (arg === '--down-only') {
      opts.downOnly = true;
    } else if (arg === '--help' || arg === '-h') {
      printUsage();
      process.exit(0);
    } else {
      console.error(`Unknown option: ${arg}`);
      printUsage();
      process.exit(2);
    }
  }
  return opts;
}

function runCmd(cmd, args, options = {}) {
  const res = spawnSync(cmd, args, {
    encoding: 'utf8',
    stdio: options.inherit ? 'inherit' : 'pipe',
    cwd: options.cwd ?? SCRIPT_DIR,
    timeout: options.timeoutMs ?? 120_000,
    input: options.input,
  });
  return {
    status: res.status ?? (res.error ? 1 : 0),
    stdout: res.stdout ?? '',
    stderr: res.stderr ?? '',
    error: res.error ?? null,
  };
}

function composeArgs(extraArgs) {
  return ['compose', '-p', PROJECT_NAME, '-f', COMPOSE_FILE, ...extraArgs];
}

function execOnController(command, { user = 'hpcuser', env = {} } = {}) {
  const args = ['exec', '-T', '-u', user];
  for (const [key, val] of Object.entries(env)) {
    args.push('-e', `${key}=${val}`);
  }
  args.push('slurm-node1', 'bash', '-lc', command);
  return runCmd('docker', composeArgs(args));
}

function sleepMs(ms) {
  const arr = new Int32Array(new SharedArrayBuffer(4));
  Atomics.wait(arr, 0, 0, ms);
}

function waitForClusterIdle(timeoutSec = 60) {
  const deadline = Date.now() + timeoutSec * 1000;
  let lastOutput = '';
  while (Date.now() < deadline) {
    const res = execOnController("sinfo -h -o '%n %t'", { user: 'root' });
    lastOutput = `${res.stdout}\n${res.stderr}`.trim();
    if (res.status === 0) {
      const lines = res.stdout
        .split(/\r?\n/)
        .map((l) => l.trim())
        .filter(Boolean);
      const node1Idle = lines.some((l) => /^slurm-node1\s+idle\b/.test(l));
      const node2Idle = lines.some((l) => /^slurm-node2\s+idle\b/.test(l));
      if (node1Idle && node2Idle) {
        return { ok: true, output: res.stdout.trim() };
      }
    }
    sleepMs(1500);
  }
  return { ok: false, output: lastOutput };
}

function dumpDiagnostics() {
  console.error('\n--- Slurm Diagnostics ---');
  const ctld = execOnController('cat /var/log/slurm/slurmctld.log 2>/dev/null || true', { user: 'root' });
  if (ctld.stdout.trim()) {
    console.error('[slurmctld.log]\n' + ctld.stdout.trim());
  }
  const d1 = execOnController('cat /var/log/slurm/slurmd.log 2>/dev/null || true', { user: 'root' });
  if (d1.stdout.trim()) {
    console.error('[slurm-node1 slurmd.log]\n' + d1.stdout.trim());
  }
  const d2 = runCmd(
    'docker',
    composeArgs(['exec', '-T', '-u', 'root', 'slurm-node2', 'bash', '-lc', 'cat /var/log/slurm/slurmd.log 2>/dev/null || true'])
  );
  if (d2.stdout.trim()) {
    console.error('[slurm-node2 slurmd.log]\n' + d2.stdout.trim());
  }
  const logs = runCmd('docker', composeArgs(['logs', '--tail=40']));
  if (logs.stdout.trim() || logs.stderr.trim()) {
    console.error('[docker compose logs]\n' + (logs.stdout + logs.stderr).trim());
  }
}

function extractDistinctHosts(output) {
  const hosts = new Set();
  for (const line of output.split(/\r?\n/)) {
    const m = line.match(/\bhost=([A-Za-z0-9._-]+)\b/);
    if (m) {
      hosts.add(m[1]);
    } else if (/^slurm-node[12]$/.test(line.trim())) {
      hosts.add(line.trim());
    }
  }
  return [...hosts].sort();
}

function printSummaryTable(results) {
  console.log('\n=== Slurm + MPI 2-Container Test Summary ===');
  const nameWidth = Math.max(24, ...results.map((r) => r.name.length));
  console.log(`${'Test'.padEnd(nameWidth)}  ${'Status'.padEnd(8)}  Details`);
  console.log(`${'-'.repeat(nameWidth)}  ${'-'.repeat(8)}  ${'-'.repeat(40)}`);
  for (const r of results) {
    console.log(`${r.name.padEnd(nameWidth)}  ${r.passed ? 'PASS    ' : 'FAIL    '}  ${r.detail}`);
  }
  console.log('');
}

function main() {
  const opts = parseArgs(process.argv.slice(2));

  const dockerCheck = runCmd('docker', ['compose', 'version']);
  if (dockerCheck.status !== 0) {
    console.error('Docker Compose is unavailable on this host.');
    if (dockerCheck.stderr.trim()) console.error(dockerCheck.stderr.trim());
    process.exit(1);
  }

  if (opts.downOnly) {
    console.log('Tearing down 2-container Slurm test cluster...');
    const down = runCmd('docker', composeArgs(['down', '-v', '--remove-orphans']), { inherit: true });
    process.exit(down.status);
  }

  const results = [];
  let started = false;

  try {
    const upArgs = ['up', '-d'];
    if (opts.build) {
      upArgs.push('--build');
    }
    console.log(`Starting 2-container Slurm cluster (${COMPOSE_FILE})...`);
    const up = runCmd('docker', composeArgs(upArgs), { inherit: true, timeoutMs: 300_000 });
    if (up.status !== 0) {
      throw new Error(`docker compose up failed with exit code ${up.status}`);
    }
    started = true;

    console.log('Waiting for slurm-node1 and slurm-node2 to report idle...');
    const ready = waitForClusterIdle(60);
    if (!ready.ok) {
      dumpDiagnostics();
      throw new Error(`Slurm cluster did not become idle in time. Last sinfo: ${ready.output}`);
    }
    console.log(`Cluster idle:\n${ready.output}`);

    // Copy and compile mpi_pingpong.cpp inside /shared.
    const probeSource = fs.readFileSync(PROBE_SRC, 'utf8');
    const copyRes = runCmd(
      'docker',
      composeArgs(['exec', '-T', '-u', 'hpcuser', 'slurm-node1', 'bash', '-lc', 'cat > /shared/mpi_pingpong.cpp']),
      { input: probeSource }
    );
    if (copyRes.status !== 0) {
      throw new Error(`Failed to copy mpi_pingpong.cpp into /shared: ${copyRes.stderr}`);
    }

    const compileRes = execOnController(
      'mpicxx -O2 -std=c++17 /shared/mpi_pingpong.cpp -o /shared/mpi_pingpong'
    );
    if (compileRes.status !== 0) {
      throw new Error(`Failed to compile mpi_pingpong.cpp:\n${compileRes.stdout}\n${compileRes.stderr}`);
    }

    // Test 1: Slurm 2-node allocation via srun hostname.
    const t1 = execOnController('srun -N2 -n2 hostname');
    const t1Hosts = extractDistinctHosts(t1.stdout);
    const t1Pass =
      t1.status === 0 && t1Hosts.includes('slurm-node1') && t1Hosts.includes('slurm-node2');
    results.push({
      name: '1. Slurm Allocation (srun hostname)',
      passed: t1Pass,
      detail: t1Pass
        ? `hosts=[${t1Hosts.join(', ')}]`
        : `rc=${t1.status} out=${t1.stdout.trim()} err=${t1.stderr.trim()}`,
    });

    // Test 2: Cross-container MPI via srun.
    // Force TCP BTL explicitly so Docker bridge networking works deterministically.
    const t2 = execOnController('srun -N2 -n2 /shared/mpi_pingpong', {
      env: {
        OMPI_MCA_btl: 'tcp,self',
        OMPI_MCA_btl_tcp_if_include: 'eth0',
      },
    });
    const t2Hosts = extractDistinctHosts(t2.stdout);
    const t2Pass = t2.status === 0 && t2Hosts.length >= 2;
    results.push({
      name: '2. Cross-Container MPI (srun)',
      passed: t2Pass,
      detail: t2Pass
        ? `hosts=[${t2Hosts.join(', ')}]`
        : `rc=${t2.status} out=${t2.stdout.trim()} err=${t2.stderr.trim()}`,
    });

    // Test 3: Cross-container MPI via mpirun over SSH.
    // Pass --mca btl tcp,self explicitly for Docker container bridge networking.
    const t3 = execOnController(
      'mpirun --mca btl tcp,self --mca btl_tcp_if_include eth0 -np 2 -host slurm-node1:1,slurm-node2:1 /shared/mpi_pingpong'
    );
    const t3Hosts = extractDistinctHosts(t3.stdout);
    const t3Pass = t3.status === 0 && t3Hosts.length >= 2;
    results.push({
      name: '3. Cross-Container MPI (mpirun)',
      passed: t3Pass,
      detail: t3Pass
        ? `hosts=[${t3Hosts.join(', ')}]`
        : `rc=${t3.status} out=${t3.stdout.trim()} err=${t3.stderr.trim()}`,
    });

    printSummaryTable(results);

    const allPassed = results.every((r) => r.passed);
    if (!allPassed) {
      dumpDiagnostics();
      process.exitCode = 1;
    }
  } catch (err) {
    console.error(`ERROR: ${err.message}`);
    process.exitCode = 1;
  } finally {
    if (started && !opts.keepUp) {
      console.log('Tearing down 2-container Slurm test cluster...');
      runCmd('docker', composeArgs(['down', '-v', '--remove-orphans']), { inherit: true });
    } else if (started && opts.keepUp) {
      console.log('Keeping containers running (--keep-up). Tear down later with --down-only.');
    }
  }
}

main();
