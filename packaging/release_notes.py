#!/usr/bin/env python3
"""Turns the commits of a release into a short "what's new" for the update window (docs/releasing.md).

    release_notes.py RANGE [--max 8] > changes.txt      e.g. release_notes.py abc123..def456
    release_notes.py --stdin < messages.txt              one commit message per record, records split by \\x1e

Each line out is one change for people using the app, sorted into New, Improved and Fixed:

    New: Open SVG files as editable paths
    Fixed: Brush strokes no longer lag on large canvases

The update window groups the lines by that word, and merges the notes of every build between the installed version
and the offered one, so skipping a few builds still shows everything they brought.

What's left out: commits only about the build, tests, CI, docs or upstream bookkeeping, merge commits (their pull
request's title is used instead), reverts, and duplicates. Pull request numbers like "(#12)" and conventional-commit
prefixes ("feat:", "fix(ui):") are dropped from the text; the prefix still decides the group.
"""
import argparse
import re
import subprocess
import sys

KINDS = ('New', 'Improved', 'Fixed')

# Commits whose subject starts like this are about the project, not the app.
INTERNAL = re.compile(
    r'^(ci|build|tests?|docs?|chore|style|refactor|wip|upstream|deps?|bump|release|readme|lint|format|cleanup|tooling)'
    r'\b[\s:(/-]', re.I)
INTERNAL_WORDS = re.compile(r'^(merge branch|merge remote|revert\b|bump\b|update (readme|upstream\.md|docs?)\b)', re.I)
CONVENTIONAL = re.compile(r'^(\w+)(\([^)]*\))?!?:\s*')
PR_NUMBER = re.compile(r'\s*\((#\d+(,\s*)?)+\)\s*$')
MERGE_PR = re.compile(r'^Merge pull request #\d+ from \S+', re.I)

FIX_TYPES = {'fix', 'fixed', 'bugfix', 'hotfix'}
IMPROVE_TYPES = {'perf', 'improve', 'improved', 'improvement', 'ux', 'polish'}
NEW_TYPES = {'feat', 'feature', 'add', 'new'}
FIX_WORDS = re.compile(r'\b(fix(es|ed)?|crash(es|ed)?|bug|broken|no longer|regression|wrong|correct(ly|s|ed)?|'
                       r'instead of|again|restore[sd]?|missing)\b', re.I)
IMPROVE_WORDS = re.compile(r'\b(faster|speed(s|ed)? up|quicker|smoother|improve[sd]?|better|clearer|less memory|'
                           r'tidier|polish(ed)?|widen(s|ed)?|larger|smaller|sharper|refine[sd]?)\b', re.I)


def classify(subject):
    """(kind, text) for a commit subject, or None when it isn't something people using the app would notice."""
    subject = subject.strip()
    if not subject or INTERNAL_WORDS.match(subject):
        return None
    kind = None
    match = CONVENTIONAL.match(subject)
    if match:
        prefix = match.group(1).lower()
        if prefix in FIX_TYPES:
            kind = 'Fixed'
        elif prefix in IMPROVE_TYPES:
            kind = 'Improved'
        elif prefix in NEW_TYPES:
            kind = 'New'
        elif INTERNAL.match(subject):
            return None
        else:
            # "Brush: …", "PSD: …": an area of the app, which stays part of the text.
            match = None
        if match:
            subject = subject[match.end():]
    elif INTERNAL.match(subject):
        return None
    subject = PR_NUMBER.sub('', subject).strip().rstrip('.')
    if not subject:
        return None
    subject = subject[0].upper() + subject[1:]
    if kind is None:
        if FIX_WORDS.search(subject):
            kind = 'Fixed'
        elif IMPROVE_WORDS.search(subject):
            kind = 'Improved'
        else:
            kind = 'New'
    return kind, subject


def notes(messages, limit):
    seen = set()
    out = {kind: [] for kind in KINDS}
    for message in messages:
        lines = [line.strip() for line in message.strip().splitlines()]
        if not lines:
            continue
        subject = lines[0]
        if MERGE_PR.match(subject):
            # A merged pull request: its title is the first line of the body.
            subject = next((line for line in lines[1:] if line), '')
        result = classify(subject)
        if not result:
            continue
        kind, text = result
        key = re.sub(r'\W+', ' ', text.lower()).strip()
        if key in seen:
            continue
        seen.add(key)
        out[kind].append(text)
    lines = ['%s: %s' % (kind, text) for kind in KINDS for text in out[kind]]
    return lines[:limit] if limit else lines


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument('range', nargs='?', help='a git revision range, such as v0.1.0..v0.2.0')
    parser.add_argument('--stdin', action='store_true', help='read commit messages split by \\x1e from stdin')
    parser.add_argument('--max', type=int, default=12, help='at most this many lines (0: all)')
    args = parser.parse_args()
    if args.stdin:
        messages = sys.stdin.read().split('\x1e')
    else:
        if not args.range:
            parser.error('give a range or --stdin')
        log = subprocess.run(['git', 'log', '--no-merges', '--format=%B%x1e', args.range],
                             capture_output=True, text=True, check=False).stdout
        merges = subprocess.run(['git', 'log', '--merges', '--format=%B%x1e', args.range],
                                capture_output=True, text=True, check=False).stdout
        messages = log.split('\x1e') + merges.split('\x1e')
    for line in notes(messages, args.max):
        print(line)


if __name__ == '__main__':
    main()
