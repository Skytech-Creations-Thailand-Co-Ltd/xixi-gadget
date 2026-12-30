# Security and public release

This repository is public. Keep sensitive data out of commits, issues and reports.

Never commit:

- Tailscale, Cloudflare, or OpenAI credentials, API keys, auth keys, or tunnel
  identifiers.
- Device pairing secrets, serial-to-owner mappings, personal hostnames, private
  IP addresses, or account identifiers.
- Audio, transcripts, customer data, local logs, or credential-store exports.

Keep local key files outside the checkout and restrict access to their owner.
Treat generated provisioning images as plaintext secrets. Use clearly fake
values in examples.

Before publishing updates

1. Scan the complete Git history and the current tree for secrets and personal
   data.
2. Review dependencies, licenses, build artifacts, and generated files.
3. Remove private endpoints and machine-specific paths from documentation.
4. Review the final diff and repository settings before changing visibility.

## Reporting a vulnerability

Please do not post security-sensitive details in a public issue. Use GitHub’s private vulnerability reporting option from the repository Security tab when available. Include the affected revision, impact and a minimal reproduction, and remove secrets or personal data from any supporting material.
