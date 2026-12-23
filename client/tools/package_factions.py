"""Resource version helper from the Windows packager."""
import re

def windows_version(value):
    """Return the release channel and the four WORDs used in Windows resources."""
    match = re.fullmatch(r'(0|[1-9]\d*)\.(0|[1-9]\d*)\.(0|[1-9]\d*)(?:-(alpha|beta|rc)\.([1-9]\d*))?', value, re.ASCII)
    if not match:
        raise ValueError('Version must be MAJOR.MINOR.PATCH[-alpha.N|-beta.N|-rc.N]')
    numbers = [int(match[i]) for i in (1, 2, 3)] + [int(match[5] or 0)]
    if any(n > 65535 for n in numbers):
        raise ValueError('Version exceeds Windows resource limits')
    return match[4] or 'stable', ','.join(map(str, numbers))
# Stragglers Online changes on 2026-11-16, 2026-11-17, 2026-11-18, 2026-12-19, 2026-12-21, 2026-12-22. See CHANGES.md.
