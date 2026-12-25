"""Convert Horizon's English publication drafts into its signed notes payload.

Run with the read-only directory containing the texte-github-<version>.md
files and the output path for the notes target. The publisher signs the
result separately. Editorial metadata below supplies the dates and audience
impact missing from the drafts, and assigns their individual changes to the
three sections used in Horizon.
"""

import argparse
import json
import re
from pathlib import Path


RELEASES = {
    '143': (
        '2026-12-22',
        'See your own session average, more complete counts of active miners and mining diagnostics.',
        'See your node’s connections, requests and health, plus its unpaid rosettes.',
        'See paid rosettes and connected Light Miners in the network view; node failover can still take about three minutes.',
    ),
    '143.1': (
        '2026-12-23',
        'See cached tickets at startup, with rosettes that no longer flicker or clip.',
        'Opening Number Lens reads new blocks from the node and batches the first read; Core stays on the Beta 143 version.',
        'Tickets show cached results on opening, and Number Lens fills on Ubuntu once data arrives.',
    ),
    '144': (
        '2026-12-24',
        'The search starts at 1.48e20 with tickets renumbered, ahead-of-time reservations, persistent audits and a four-GPU limit per identity.',
        'Update to follow the same chain under the new rules; a node that mined an incompatible branch will reread the chain on first start.',
        'Busy nodes allow two minutes of silence, and clients without a node get connection priority.',
    ),
    '145': (
        '2026-12-24',
        'Track Golds and earnings, follow miners, and export your own reported gaps; the Beta 144 mining engine stays in use.',
        'Horizon reports a refused node restart and restarts a node that stops without a reason; the Beta 144 Core stays in use.',
        'Explorer, wallet, chat and exports gain the same new tools without any change to the network rules.',
    ),
    '146': (
        '2026-12-24',
        'Difficulty targets six Golds per hour and rounds to 0.01; tickets keep the difficulty from when their ranges started.',
        'Update Core to follow the chain after the new difficulty rule activates on 24 December.',
        'The client and mining engine stay on the Beta 145 versions; use a node that follows the Beta 146 rule.',
    ),
    '147': (
        '2026-12-25',
        'See the difficulty that a new range will get, spend less CPU on the mining tab and follow paid or waiting rosettes.',
        'See peers and their block traffic, with the same Core and network rules as Beta 146.',
        'Use the improved wallet and Explorer with a Beta 146 node; cached tickets appear when tab 02 opens.',
    ),
    '148': (
        '2026-12-25',
        'A restarted card resumes its audit, several cards can mine on one computer, and each card at work has its own Searching row.',
        'The node stops cleanly with Windows, a full reindex works again, and its height is compared with the other nodes.',
        'Another node takes over at once when yours goes down, and a lost submission or a refused audit no longer holds your card.',
    ),
    '149': (
        '2026-12-26',
        'See your day on Home, your cards in tab 01, and change your public name without losing history or payments.',
        'Watch the exchanges of your node as they happen, with the places it really offers to Light Miners; the Beta 148 Core stays in use.',
        'Keep using a node of Beta 146 or later and the Beta 148 engine, with new Home, wallet, chat and Number Lens screens.',
    ),
}

ADDED = {
    '143': ('In Session, a white line', 'On a full node, rosettes appear',
            'New view Closest large gaps', 'Diagnostics name the last crash'),
    '144': ('The next ticket is reserved', 'Restart node is available',
            'The node owner may set a lower limit', 'A ticket shows Reserved'),
    '145': ('The life of a block', 'Mine shows your own blocks',
            'Miners, records and charts', 'Share copies a block',
            'Address book', 'The way of a payment', 'Receive makes a payment request',
            'Reactions under messages', 'Roles, channels and categories',
            'Moderation from a right-click', 'A link to YouTube', 'Your reports',
            'Lists can be saved as an Excel workbook', 'Vanity is built again'),
    '147': ('The block being built shows three columns', 'A payment that waits',
            'A ticket number that nobody has yet', 'One click on FIRST MISSING TICKET',
            'Ctrl+1 to Ctrl+7'),
    '148': ('A new journal records', 'Several cards can mine together', 'If the window ever freezes'),
    '149': ('Horizon opens on a Home page', 'Owners, admins and moderators can publish',
            'The card beside the clock', 'CURRENT WINDOW shows its 4,000 tickets',
            'The PGN tab shows one small graphics card', 'Merit records are split',
            'A click on a miner', 'A miner can change its public name',
            'An owner, an admin or a moderator', 'The Changelog button'),
}

FIXED = {
    '143': ('A node that answers late', 'A message whose confirmation is late',
            'A click no longer leaves a button outlined', 'Closing Horizon always ends'),
    '143.1': ('On Ubuntu, tab 03 could stay', 'Rosettes in tab 02 are no longer cut',
              'On Ubuntu, tabs 02 and 03', 'Closing Horizon stops the comparisons'),
    '144': ('A refused or useless request', 'Fixed:', 'A node stopped by a full disk',
            'After a system error', 'Rosettes of tickets without a Gold are kept'),
    '145': ('A payment whose answer was lost', 'When Windows runs out of memory',
            'Horizon opens again by itself', 'When the node stops without a reason'),
    '146': ('It is computed to the nearest',),
    '147': ('A Gold is no longer drawn', 'From the PGN Core wallet',
            'Receive never proposes an address'),
    '148': ('Two computers sharing one identity', 'A reserved audit is no longer lost',
            'An audit started right after', 'A lost submission', 'A refused or lost audit',
            'A slow GPU launch', 'The node shuts down cleanly', '"UP TO DATE" no longer',
            'A block refused without', 'A full reindex', 'The graph of tab 02 no longer flickers'),
    '149': ('Several movements of Beta 147 were incomplete', 'A late answer of the node',
            'A Gold proof that could not be built', 'A long read no longer leaves',
            'Members are listed once'),
}

# Keep sentences together when the second would lose its subject or the
# result of the change when shown as a separate entry in a search result.
CONDENSE = {
    'In Session, a white line':
        'In Session, a white line shows your average for an equal number of positions once you have enough history, except for Gold if its target changed.',
    'Number Lens (tab 03) keeps':
        'Number Lens (tab 03) keeps published gaps locally and reads just the new blocks on startup.',
    'Extremes per ticket is computed':
        'Extremes per ticket now takes about half a second instead of about two minutes per start, with slight last-digit differences for a few very wide intervals.',
    'On Ubuntu, tab 03 could stay':
        'On Ubuntu, tab 03 could stay on “Not connected” but now fills with the published gaps automatically.',
    'The search moves back':
        'The search moves back to 1.48e20 while the chain, coins, Golds and results stay in place.',
    'Ticket numbers follow the position':
        'Ticket 1 now starts at 1.48e20 and every earlier ticket gains 8,000 in its number, so ticket 3294 becomes 11294 with its gaps and coins intact.',
    'Everybody must install':
        'Everybody must install this version or a later one to keep following the chain after the new rules activate.',
    'A computer that mined alone':
        'On first start after the update, a node that mined alone on an incompatible version discards that branch and reads the chain again.',
    'The card no longer waits for the network':
        'The card continues from a ticket through its audits and into the next ticket, though a heavily loaded node can still cause a short pause.',
    'From 24 December, 11:00 UTC, one mining identity':
        'From 24 December at 11:00 UTC, a mining identity supports up to four GPUs across its computers, with a second identity needed beyond four.',
    'A rosette sent to a node is kept':
        'A node keeps a rosette until payment, and the miner automatically resends any rosette it previously gave up too early.',
    'Fixed: a Gold or a near miss could be lost':
        'Fixed: a ticket keeps the difficulty read at reservation until it is paid, so a change while it runs cannot lose a Gold or a near miss.',
    'A full node measures how many Light Miners':
        'A full node measures and advertises how many Light Miners it supports. The node owner may set a lower limit in the Network window.',
    'The list, the CSV and the file export':
        'The report list, CSV and file export include all reports in newest-first order.',
    'A range is the calculation':
        'Across the app, range means the calculation, audit means its verification, and ticket means the whole work item.',
    'Receive makes a payment request':
        'Receive makes a payment request you can copy and paste into Send to fill the payment details.',
    'Reactions under messages':
        'Reactions under messages appear separately from messages in the history.',
    'Vanity is built again':
        'Vanity is built again on Windows and keeps its files in your user folder.',
    'Horizon opens again by itself':
        'Horizon opens again by itself on Windows if it was open when Windows Update restarted the computer.',
    'It is computed to the nearest':
        'It is computed to the nearest 0.01 to correct the excess Golds per hour caused by rounding to 0.1.',
    'A payment that waits':
        'A payment that waits can be replaced with a higher-fee transaction while the amounts sent to its recipients stay the same.',
    'Several movements of Beta 147 were incomplete':
        'Several movements of Beta 147 were incomplete and now play to the end, with the result visible after they stop.',
    'Rosette proofs leave with the report':
        'Rosette proofs leave with the report or right after it, without waiting for the miner to come back online.',
    'Profile pictures appear everywhere':
        'Profile pictures appear in the chat, the members and the leaderboard, chosen and cropped on one page.',
    'Each rosette pot keeps its level':
        'Each rosette pot keeps its level visible, filling when coins come in and emptying when they are paid.',
    'The green curve is what the cards compute':
        'The green curve shows work computed by the cards, and the white line shows settled tickets averaged over four hours.',
}

# Paragraphs containing historical warnings and known issues are distinct from
# change entries. The role summaries above retain upgrade-relevant warnings.
KNOWN = {'Known in this release', 'Known issues', 'Known limitation'}
TITLE = re.compile(r'^\*\*(PGN Horizon Beta ([0-9.]+) · Gold Testnet)\*\*')
HEADING = re.compile(r'^\*\*([^*]+)\*\*$')
SENTENCES = re.compile(r'(?<=[.!?])\s+(?=["“]?[A-Z])')
MAX_BYTES = 64 * 1024


def plain(text):
    return text.replace('**', '').replace('`', '')


def release_record(source, version):
    lines = source.splitlines()
    first = next((line.strip() for line in lines if line.strip()), '')
    title = TITLE.match(first)
    if not title or title[2] != version:
        raise ValueError(f'expected title for Beta {version}')

    date, miner, node, light_miner = RELEASES[version]
    record = dict(version=version, title=title[1], date=date, added=[], improved=[], fixed=[],
                  impact=dict(miner=miner, node=node, light_miner=light_miner))
    rules = {prefix: 'added' for prefix in ADDED.get(version, ())}
    rules.update((prefix, 'fixed') for prefix in FIXED.get(version, ()))
    seen = set()
    section = ''
    for line in lines:
        line = line.strip()
        heading = HEADING.fullmatch(line)
        if heading:
            section = heading[1]
        if not section or section in KNOWN or not line.startswith('- '):
            continue

        note = plain(line[2:])
        note = next((replacement for prefix, replacement in CONDENSE.items() if note.startswith(prefix)), note)
        for sentence in SENTENCES.split(note):
            matches = [prefix for prefix in rules if sentence.startswith(prefix)]
            if len(matches) > 1:
                raise ValueError(f'overlapping classification for Beta {version}: {sentence}')
            bucket = 'improved'
            if matches:
                seen.add(matches[0])
                bucket = rules[matches[0]]
            sentence = sentence.removeprefix('Fixed: ')
            record[bucket].append(f'{section} · {sentence}')

    if not any(record[bucket] for bucket in ('added', 'improved', 'fixed')):
        raise ValueError(f'no change entries for Beta {version}')
    if missing := sorted(rules.keys() - seen):
        raise ValueError(f'Beta {version} classification no longer matches: {missing[0]}')
    return record


def build(publication, through):
    versions = list(RELEASES)
    history = []
    for version in reversed(versions[:versions.index(through) + 1]):
        source = publication / f'texte-github-{version}.md'
        try:
            history.append(release_record(source.read_text(encoding='utf-8-sig'), version))
        except (OSError, ValueError) as error:
            raise ValueError(f'{source.name}: {error}') from error
    payload = (json.dumps(history, ensure_ascii=False, indent=2) + '\n').encode('utf-8')
    if len(payload) > MAX_BYTES:
        raise ValueError(f'notes exceed {MAX_BYTES} bytes')
    return payload, len(history)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('publication', type=Path, help='directory containing publication Markdown')
    parser.add_argument('output', type=Path, help='path to the release-notes-<release>-<sequence>.json target')
    parser.add_argument('--through', choices=RELEASES, default=next(reversed(RELEASES)))
    args = parser.parse_args()
    try:
        payload, count = build(args.publication, args.through)
        args.output.write_bytes(payload)
    except (OSError, ValueError) as error:
        parser.exit(1, f'{error}\n')
    print(f'{args.output.name}: {count} releases, {len(payload)} bytes')


if __name__ == '__main__':
    main()
