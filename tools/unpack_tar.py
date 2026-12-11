"""unpack_tar.py <archive> <destination> -- unpack a .tar / .tar.gz / .tar.xz with Python's own tarfile module.

Used by prepare_workspace.ps1 instead of Windows' tar.exe, which on Windows 10 has no built-in xz support and can
hang on a .tar.xz. Members are checked with tarfile's 'data' filter where this Python has it (3.11.4+)."""
import sys
import tarfile

archive, destination = sys.argv[1], sys.argv[2]
options = {'filter': 'data'} if hasattr(tarfile, 'data_filter') else {}
with tarfile.open(archive) as tar:
    tar.extractall(destination, **options)
print('Unpacked.')
