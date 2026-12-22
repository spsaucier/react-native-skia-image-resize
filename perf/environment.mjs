import { execFileSync } from 'node:child_process';
import { readFileSync } from 'node:fs';
import os from 'node:os';

export function environment() {
  const cpuinfo = readFileSync('/proc/cpuinfo', 'utf8');
  const field = (name) =>
    cpuinfo.match(new RegExp(`^${name}\\s*: (.*)$`, 'm'))?.[1];
  const release = readFileSync('/etc/os-release', 'utf8');
  return {
    date: new Date().toISOString(),
    commit: execFileSync('git', ['log', '-1', '--format=%h', '--', '../cpp'], {
      cwd: new URL('.', import.meta.url),
      encoding: 'utf8',
    }).trim(),
    cpu: `${field('model name')} (family ${field('cpu family')}, model ${field('model')})`,
    cores: os.availableParallelism(),
    virtualMachine: /^flags.*\bhypervisor\b/m.test(cpuinfo),
    ramGiB: +(os.totalmem() / 2 ** 30).toFixed(1),
    os: `${release.match(/PRETTY_NAME="(.*)"/)[1]}, Linux ${os.release()}, ${os.arch()}`,
    node: process.version,
    v8: process.versions.v8,
    loadAverageAtStart: os.loadavg(),
  };
}

export function median(values) {
  const sorted = [...values].sort((a, b) => a - b);
  const middle = sorted.length >> 1;
  return sorted.length % 2
    ? sorted[middle]
    : (sorted[middle - 1] + sorted[middle]) / 2;
}

export function summary(values) {
  return {
    n: values.length,
    median: median(values),
    min: Math.min(...values),
    max: Math.max(...values),
  };
}
