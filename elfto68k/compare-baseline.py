"""Compare standalone elfto68k output with its compiler's reference."""
import argparse
import difflib
import gzip
from pathlib import Path
import sys

ROOT = Path(__file__).resolve().parent
sys.path.insert(0, str(ROOT.parent))
from runall import normalize


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('gcc_version')
    parser.add_argument('transcript', type=Path)
    args = parser.parse_args()
    baselines = {
        '8.2.0': 'baseline_test_elfto68k.txt',
        '16.2.0': 'baseline_test_elfto68k_linux.txt.gz',
    }
    if args.gcc_version not in baselines:
        parser.error('No elfto68k baseline for GCC ' + args.gcc_version)
    baseline = ROOT / baselines[args.gcc_version]
    print('Comparing with %s (GCC %s)' % (baseline.name, args.gcc_version), flush=True)
    try:
        opener = gzip.open if baseline.suffix == '.gz' else open
        with opener(baseline, 'rt', encoding='utf-8') as source:
            expected = source.read()
        actual = args.transcript.read_text(encoding='utf-8')
    except (OSError, EOFError, UnicodeError) as error:
        parser.error(str(error))
    options = dict(whitespace='all', runtime_fields=True, ignore_blank_lines=True,
                   ignore_lines=[r'elfto68k\.cxx\s*'])
    diff = list(difflib.unified_diff(normalize(expected, **options),
                                   normalize(actual, **options),
                                   fromfile=str(baseline), tofile=str(args.transcript),
                                   lineterm=''))
    if diff:
        print('\n'.join(diff))
    return int(bool(diff))


if __name__ == '__main__':
    sys.exit(main())
