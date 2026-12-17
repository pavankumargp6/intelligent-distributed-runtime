# Security Policy

## Supported Versions

| Version | Supported          |
| ------- | ------------------ |
| 1.x.x   | :white_check_mark: |
| < 1.0   | :x:                |

## Reporting a Vulnerability

We take security vulnerabilities seriously. If you discover a security issue, please report it responsibly:

### Preferred Method: GitHub Security Advisories

1. Navigate to the [Security Advisories](https://github.com/pavankumargp6/intelligent-distributed-runtime/security/advisories) page
2. Click "Report a vulnerability"
3. Fill in the details

### Alternative: Email

Send details to: security@idr.example.com

Please include:
- Description of the vulnerability
- Steps to reproduce
- Potential impact
- Any suggested fixes
- Your contact information

## Disclosure Policy

- **Coordinated Disclosure**: We follow a coordinated disclosure process. We will acknowledge receipt within 48 hours.
- **Fix Timeline**: We aim to release a fix within 90 days for critical vulnerabilities, 180 days for others.
- **Credit**: We will credit reporters in the security advisory (unless anonymity is requested).
- **No Legal Action**: We will not pursue legal action against researchers who follow this policy.

## Security Architecture

### Authentication

- **HMAC-SHA256**: All messages in secure mode are authenticated with HMAC-SHA256
- **Role-based secrets**: Separate secrets for workers, clients, and coordinator
- **Per-identity credentials**: Optional per-worker and per-client credential files
- **Credential rotation**: Support for reloading credentials without restart
- **Replay protection**: Timestamped messages with bounded replay cache (sharded per identity)
- **Constant-time MAC comparison**: Timing attack resistance

### Transport Security (TLS 1.3)

- **TLS 1.3 only**: Minimum and maximum version pinned to TLS 1.3
- **mTLS support**: Optional mutual TLS with client certificate verification
- **Certificate verification**: Full X.509 chain validation
- **SNI support**: Server Name Indication for client connections
- **No plaintext production**: Insecure mode restricted to loopback only

### Sandbox

- **Namespaces**: User, UTS, Mount, PID (optional), Network (optional)
- **seccomp-bpf**: Strict mode syscall filtering
- **rlimits**: CPU time, file size, file descriptors, process count
- **cgroups v2**: Resource isolation and limits
- **chroot**: Filesystem isolation

> **Important**: The sandbox is **not a security boundary**. It provides defense-in-depth resource isolation but does not guarantee containment against kernel exploits, hardware side-channels, or malicious hypervisor behavior. Production deployments requiring strong isolation should use dedicated hosts or VMs.

### Authentication (v0.9.0+)

- **Per-identity credentials are enforced only after v0.9.0**. Prior versions used shared secrets for all workers/clients; the F5/F6 remediation adds HKDF-derived per-plane keys and per-identity credential lookup.
- **mTLS is mandatory when IDR_TLS=1**. TLS alone (without client certificate verification) is not sufficient; the coordinator fails closed if IDR_TLS=1 is set but CA file or client cert is missing.
- **Role-based secrets**: Separate secrets for workers, clients, and coordinator
- **Per-identity credentials**: Optional per-worker and per-client credential files
- **Credential rotation**: Support for reloading credentials without restart
- **Replay protection**: Timestamped messages with bounded replay cache (sharded per identity)
- **Constant-time MAC comparison**: Timing attack resistance

### Authorization

- **Command allowlists**: Configurable list of permitted commands
- **Size limits**: Per-argument and total command line length limits
- **Quotas**: Per-client concurrent task limits and rate limiting
- **Global limits**: Maximum concurrent tasks

### Audit & Monitoring

- **Structured logging**: JSON-formatted audit trail
- **Metrics endpoint**: Prometheus-compatible /api/metrics
- **WAL integrity**: Write-ahead log with SHA-256 checksums

## Threat Model

### In Scope

- Network protocol implementation (framing, parsing, serialization)
- Authentication and authorization logic
- Task execution sandbox
- WAL durability and recovery
- Configuration parsing

### Out of Scope

- Operating system kernel vulnerabilities
- Hardware side-channels (Spectre, Meltdown, etc.)
- Physical access to the coordinator host
- Supply chain attacks on dependencies (mbedTLS, etc.)
- Denial of service via resource exhaustion (mitigated by quotas)

## Known Mitigations

| Threat | Mitigation |
|--------|------------|
| Replay attacks | Timestamp + sharded MAC cache |
| Credential theft | Per-identity secrets, rotation support |
| Command injection | Allowlist + argument validation |
| Sandbox escape | Namespaces + seccomp + rlimits + cgroups |
| Memory corruption | AddressSanitizer, UBSan, static analysis |
| Timing attacks | Constant-time MAC comparison |
| TLS downgrade | TLS 1.3 only, pinned versions |

## Security Checklist for Deployments

- [ ] Run in secure mode (IDR_INSECURE unset)
- [ ] Use strong random secrets (64+ bytes)
- [ ] Enable TLS with valid certificates
- [ ] Enable mTLS for worker/client connections
- [ ] Configure command allowlist (IDR_ALLOWED_COMMANDS)
- [ ] Set appropriate resource limits (IDR_RLIMITS, IDR_CGROUP_PATH)
- [ ] Enable seccomp (IDR_SECCOMP)
- [ ] Use sandbox directory (IDR_SANDBOX_DIR)
- [ ] Configure per-client quotas (IDR_CLIENT_QUOTA_FILE)
- [ ] Monitor metrics endpoint for anomalies
- [ ] Regular credential rotation

## Version History

| Version | Date | Changes |
|---------|------|---------|
| 1.0.0   | 2026-12-07 | Initial release with TLS 1.3, mTLS, sandbox, quotas, fuzzing |

## Contact

For security questions: security@idr.example.com
For general questions: github issues