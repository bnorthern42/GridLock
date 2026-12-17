#!/usr/bin/env node
/**
 * Local-only Caliper runner for GridLock developer workflows (screenshot capture,
 * real .cali output verification, and ad-hoc profiling).
 *
 * Strictly local: skips execution when CI or GITHUB_ACTIONS is set in the environment.
 * Zero external npm dependencies (Node.js standard library only).
 */

import { spawnSync } from 'node:child_process';
import fs from 'node:fs';
import path from 'node:path';
import process from 'node:process';

const VALID_MODES = new Set(['serial', 'mpi', 'omp', 'ld-preload']);

const DEFAULT_TARGET_CANDIDATES = [
  'build/matmul',
  'builddir/matmul',
  'build/caliper_matmul',
  'tutorial/matmul',
  'examples/matmul',
];

const COMMON_LIBCALIPER_PATHS = [
  '/usr/local/lib64/libcaliper.so',
  '/usr/local/lib/libcaliper.so',
  '/usr/lib64/libcaliper.so',
  '/usr/lib/libcaliper.so',
  '/usr/lib/x86_64-linux-gnu/libcaliper.so',
  '/usr/lib/aarch64-linux-gnu/libcaliper.so',
];

function isTruthyEnv(value) {
  if (!value) return false;
  const norm = String(value).trim().toLowerCase();
  return norm !== '' && norm !== '0' && norm !== 'false';
}

function printUsage() {
  console.log(`Usage: node scripts/run_caliper.mjs [options] [-- <target-args...>]

Options:
  --target <path>        Binary to run (defaults to built matmul example if present)
  --mode <mode>          One of: serial, mpi, omp, ld-preload (default: serial)
  --np <ranks>           MPI rank count for mpi mode (default: 4)
  --threads <n>          OpenMP thread count for omp mode (default: 4)
  --config <spec>        Explicit CALI_CONFIG string (overrides mode default)
  --out <file.cali>      Output .cali file path (default: build/caliper_out.cali)
  --preload <path>       Explicit libcaliper.so path for ld-preload mode
  --query                Run "cali-query -t <out>" after execution
  --skip-if-missing      Exit 0 with a notice if target, libcaliper, or tools are missing
  -h, --help             Show this help message
`);
}

function parseArgs(argv) {
  const opts = {
    target: '',
    mode: 'serial',
    np: 4,
    threads: 4,
    config: '',
    out: 'build/caliper_out.cali',
    preload: '',
    query: false,
    skipIfMissing: false,
    help: false,
    targetArgs: [],
  };

  for (let i = 0; i < argv.length; i += 1) {
    const arg = argv[i];
    if (arg === '--') {
      opts.targetArgs = argv.slice(i + 1);
      break;
    }
    if (arg === '-h' || arg === '--help') {
      opts.help = true;
    } else if (arg === '--query') {
      opts.query = true;
    } else if (arg === '--skip-if-missing') {
      opts.skipIfMissing = true;
    } else if (arg === '--target' && i + 1 < argv.length) {
      opts.target = argv[++i];
    } else if (arg.startsWith('--target=')) {
      opts.target = arg.slice('--target='.length);
    } else if (arg === '--mode' && i + 1 < argv.length) {
      opts.mode = argv[++i];
    } else if (arg.startsWith('--mode=')) {
      opts.mode = arg.slice('--mode='.length);
    } else if (arg === '--np' && i + 1 < argv.length) {
      opts.np = Number.parseInt(argv[++i], 10);
    } else if (arg.startsWith('--np=')) {
      opts.np = Number.parseInt(arg.slice('--np='.length), 10);
    } else if (arg === '--threads' && i + 1 < argv.length) {
      opts.threads = Number.parseInt(argv[++i], 10);
    } else if (arg.startsWith('--threads=')) {
      opts.threads = Number.parseInt(arg.slice('--threads='.length), 10);
    } else if (arg === '--config' && i + 1 < argv.length) {
      opts.config = argv[++i];
    } else if (arg.startsWith('--config=')) {
      opts.config = arg.slice('--config='.length);
    } else if (arg === '--out' && i + 1 < argv.length) {
      opts.out = argv[++i];
    } else if (arg.startsWith('--out=')) {
      opts.out = arg.slice('--out='.length);
    } else if (arg === '--preload' && i + 1 < argv.length) {
      opts.preload = argv[++i];
    } else if (arg.startsWith('--preload=')) {
      opts.preload = arg.slice('--preload='.length);
    } else {
      console.error(`Unknown argument: ${arg}`);
      printUsage();
      process.exit(2);
    }
  }

  return opts;
}

function isExecutableFile(filePath) {
  try {
    fs.accessSync(filePath, fs.constants.X_OK);
    return fs.statSync(filePath).isFile();
  } catch {
    return false;
  }
}

function findExecutableOnPath(name) {
  const pathEnv = process.env.PATH || '';
  for (const dir of pathEnv.split(path.delimiter)) {
    if (!dir) continue;
    const candidate = path.join(dir, name);
    if (isExecutableFile(candidate)) {
      return candidate;
    }
  }
  return '';
}

function findLibCaliper(explicitPath) {
  if (explicitPath) {
    const resolved = path.resolve(explicitPath);
    return fs.existsSync(resolved) ? resolved : '';
  }

  const caliQuery = findExecutableOnPath('cali-query');
  const candidates = [];
  if (caliQuery) {
    const prefix = path.resolve(path.dirname(caliQuery), '..');
    candidates.push(path.join(prefix, 'lib64', 'libcaliper.so'));
    candidates.push(path.join(prefix, 'lib', 'libcaliper.so'));
  }

  const ldLibraryPath = process.env.LD_LIBRARY_PATH || '';
  for (const dir of ldLibraryPath.split(path.delimiter)) {
    if (dir) candidates.push(path.join(dir, 'libcaliper.so'));
  }

  candidates.push(...COMMON_LIBCALIPER_PATHS);

  for (const candidate of candidates) {
    if (fs.existsSync(candidate)) {
      return candidate;
    }
  }
  return '';
}

function resolveDefaultTarget() {
  for (const rel of DEFAULT_TARGET_CANDIDATES) {
    const abs = path.resolve(rel);
    if (isExecutableFile(abs)) {
      return abs;
    }
  }
  return '';
}

function buildDefaultConfig(mode, outPath) {
  switch (mode) {
    case 'serial':
      return `runtime-profile(output=${outPath})`;
    case 'mpi':
      return `runtime-profile(output=${outPath},profile.mpi)`;
    case 'omp':
      return `runtime-profile(output=${outPath})`;
    case 'ld-preload':
      return 'callpath-sample-report';
    default:
      return `runtime-profile(output=${outPath})`;
  }
}

function prependLdPreload(existing, libPath) {
  if (!existing || existing.trim() === '') return libPath;
  const parts = existing.split(':').filter((p) => p.length > 0);
  if (parts.includes(libPath)) return existing;
  return [libPath, ...parts].join(':');
}

function failMissing(message, skipIfMissing) {
  if (skipIfMissing) {
    console.log(`[run_caliper] Skipped: ${message}`);
    process.exit(0);
  }
  console.error(`[run_caliper] Error: ${message}`);
  process.exit(1);
}

function main() {
  if (isTruthyEnv(process.env.CI) || isTruthyEnv(process.env.GITHUB_ACTIONS)) {
    console.log('run_caliper.mjs is local-only and skipped in CI');
    process.exit(0);
  }

  const opts = parseArgs(process.argv.slice(2));
  if (opts.help) {
    printUsage();
    process.exit(0);
  }

  if (!VALID_MODES.has(opts.mode)) {
    console.error(`[run_caliper] Invalid --mode "${opts.mode}". Expected: serial, mpi, omp, ld-preload.`);
    process.exit(2);
  }
  if (!Number.isInteger(opts.np) || opts.np < 1) {
    console.error(`[run_caliper] Invalid --np value: ${opts.np}`);
    process.exit(2);
  }
  if (!Number.isInteger(opts.threads) || opts.threads < 1) {
    console.error(`[run_caliper] Invalid --threads value: ${opts.threads}`);
    process.exit(2);
  }

  const targetPath = opts.target ? path.resolve(opts.target) : resolveDefaultTarget();
  if (!targetPath || !isExecutableFile(targetPath)) {
    failMissing(
      opts.target
        ? `Target binary not found or not executable: ${targetPath}`
        : 'No --target specified and no built matmul example found (checked build/matmul, builddir/matmul, tutorial/matmul).',
      opts.skipIfMissing,
    );
  }

  const libCaliperPath = findLibCaliper(opts.preload);
  if (opts.mode === 'ld-preload' && !libCaliperPath) {
    failMissing(
      opts.preload
        ? `libcaliper.so not found at: ${path.resolve(opts.preload)}`
        : 'libcaliper.so not found for ld-preload mode. Pass --preload /path/to/libcaliper.so.',
      opts.skipIfMissing,
    );
  }
  if (!libCaliperPath && !findExecutableOnPath('cali-query')) {
    failMissing(
      'LLNL Caliper installation not detected (neither libcaliper.so nor cali-query found).',
      opts.skipIfMissing,
    );
  }

  const caliQueryPath = findExecutableOnPath('cali-query');
  if (opts.query && !caliQueryPath) {
    failMissing('cali-query was requested via --query but is not on PATH.', opts.skipIfMissing);
  }

  let mpiLauncher = '';
  if (opts.mode === 'mpi') {
    mpiLauncher = findExecutableOnPath('mpirun') || findExecutableOnPath('mpiexec');
    if (!mpiLauncher) {
      failMissing('mpirun/mpiexec not found on PATH for mpi mode.', opts.skipIfMissing);
    }
  }

  const outPath = path.resolve(opts.out);
  fs.mkdirSync(path.dirname(outPath), { recursive: true });

  const caliConfig = opts.config || buildDefaultConfig(opts.mode, outPath);
  const env = { ...process.env, CALI_CONFIG: caliConfig };

  if (opts.mode === 'omp') {
    env.CALI_USE_OMPT = '1';
    env.OMP_NUM_THREADS = String(opts.threads);
  }
  if (opts.mode === 'ld-preload') {
    env.LD_PRELOAD = prependLdPreload(env.LD_PRELOAD, libCaliperPath);
  }

  const command = opts.mode === 'mpi' ? mpiLauncher : targetPath;
  const args =
    opts.mode === 'mpi'
      ? ['-np', String(opts.np), targetPath, ...opts.targetArgs]
      : [...opts.targetArgs];

  console.log(`[run_caliper] mode=${opts.mode} CALI_CONFIG=${env.CALI_CONFIG}`);
  if (opts.mode === 'omp') {
    console.log(`[run_caliper] CALI_USE_OMPT=1 OMP_NUM_THREADS=${env.OMP_NUM_THREADS}`);
  }
  if (opts.mode === 'ld-preload') {
    console.log(`[run_caliper] LD_PRELOAD=${env.LD_PRELOAD}`);
  }

  const runResult = spawnSync(command, args, { env, stdio: 'inherit' });
  if (runResult.error) {
    console.error(`[run_caliper] Failed to launch ${command}: ${runResult.error.message}`);
    process.exit(1);
  }
  if (runResult.status !== 0) {
    process.exit(runResult.status ?? 1);
  }

  if (fs.existsSync(outPath)) {
    const stat = fs.statSync(outPath);
    console.log(`[run_caliper] Output: ${outPath} (${stat.size} bytes)`);
    if (opts.query) {
      const queryResult = spawnSync(caliQueryPath, ['-t', outPath], { stdio: 'inherit' });
      if (queryResult.status !== 0) {
        process.exit(queryResult.status ?? 1);
      }
    }
  } else if (opts.mode !== 'ld-preload') {
    console.log(`[run_caliper] Run finished (no .cali file written at ${outPath}).`);
  }
}

main();
