#!/usr/bin/env python3
"""Adds a release to an update channel's appcast (docs/releasing.md), newest first, keeping the last few.

appcast.py FEED --version 0.2.0.57 --shown "0.2.0 (Experimental 57)" --url https://... --length N --sha256 HEX
           [--os windows] [--changes FILE] [--notes-link URL] [--title TEXT] [--keep 20]

--changes: what's new, a line a change, as packaging/release_notes.py writes it ("New: …", "Improved: …", "Fixed: …").
--notes-link: the release's page, opened from the update window's "Full release notes".
"""
import argparse
import os
import xml.etree.ElementTree as ET

SPARKLE = 'http://www.andymatuschak.org/xml-namespaces/sparkle'
ET.register_namespace('sparkle', SPARKLE)


def s(name):
    return '{%s}%s' % (SPARKLE, name)


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument('feed')
    parser.add_argument('--version', required=True)
    parser.add_argument('--shown')
    parser.add_argument('--url', required=True)
    parser.add_argument('--length', required=True, type=int)
    parser.add_argument('--sha256', required=True)
    parser.add_argument('--os', default='windows')
    parser.add_argument('--changes')
    parser.add_argument('--notes-link')
    parser.add_argument('--title')
    parser.add_argument('--keep', type=int, default=20)
    args = parser.parse_args()

    if os.path.exists(args.feed) and os.path.getsize(args.feed) > 0:
        tree = ET.parse(args.feed)
        rss = tree.getroot()
    else:
        rss = ET.Element('rss', {'version': '2.0'})
        ET.SubElement(rss, 'channel')
        tree = ET.ElementTree(rss)
    channel = rss.find('channel')

    # The same version again replaces its item (a rebuild); other systems' items for it stay.
    for old in channel.findall('item'):
        enclosure = old.find('enclosure')
        if old.findtext(s('version')) == args.version and enclosure is not None and enclosure.get(s('os')) == args.os:
            channel.remove(old)

    item = ET.Element('item')
    ET.SubElement(item, 'title').text = args.title or 'Version %s' % (args.shown or args.version)
    ET.SubElement(item, s('version')).text = args.version
    ET.SubElement(item, s('shortVersionString')).text = args.shown or args.version
    changes = ''
    if args.changes and os.path.exists(args.changes):
        with open(args.changes, encoding='utf-8') as f:
            changes = '\n'.join(line.strip() for line in f if line.strip())
    ET.SubElement(item, 'changes').text = changes
    if args.notes_link:
        ET.SubElement(item, s('releaseNotesLink')).text = args.notes_link
    ET.SubElement(item, 'enclosure', {
        'url': args.url,
        'length': str(args.length),
        s('os'): args.os,
        s('sha256'): args.sha256.lower(),
        'type': 'application/octet-stream',
    })
    channel.insert(0, item)
    for old in channel.findall('item')[args.keep:]:
        channel.remove(old)

    ET.indent(tree, space='  ')
    tree.write(args.feed, encoding='utf-8', xml_declaration=True)


if __name__ == '__main__':
    main()
