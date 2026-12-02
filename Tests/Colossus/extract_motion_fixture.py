#!/usr/bin/env python3
"""Extract just the checked-in GLB's small skeleton for the CPU gait fixture.

The runtime loader is tested separately; this keeps the motion regression fast
and does not decode/duplicate the 130 MB of render mesh data. A checkout without
LFS payload still runs the normalized authoring-rig tests.
"""
import json
from pathlib import Path
import struct
import sys

source, target = map(Path, sys.argv[1:])
if not source.exists():
    raise SystemExit(0)
with source.open('rb') as stream:
    header = stream.read(20)
    if len(header) != 20 or header[:4] != b'glTF':
        raise SystemExit(0)
    length, kind = struct.unpack_from('<II', header, 12)
    if kind != 0x4e4f534a or length > 1024 * 1024:
        raise SystemExit('Unexpected GLB JSON chunk for motion fixture')
    data = json.loads(stream.read(length))
indices = data['skins'][0]['joints']
parents = {child: parent for parent, node in enumerate(data['nodes'])
           for child in node.get('children', [])}
def values(items):
    return ','.join(f'{float(value):.17g}' for value in items)
lines = ['static EnduranceColossus::Colossus actualRigFixture() {',
         'EnduranceColossus::Colossus a;', 'std::vector<glm::mat4> globals;']
for index in indices:
    node = data['nodes'][index]
    parent = parents.get(index, -1)
    parent = indices.index(parent) if parent in indices else -1
    rotation = node.get('rotation', [0, 0, 0, 1])
    rotation = [rotation[3], *rotation[:3]]
    lines += ['{ EnduranceColossus::Bone b;',
              f'b.name={json.dumps(node["name"])}; b.parent={parent};',
              'b.restLocal=glm::translate(glm::mat4(1),glm::vec3(' + values(node.get('translation', [0, 0, 0])) + '))*',
              'glm::mat4_cast(glm::quat(' + values(rotation) + '))*',
              'glm::scale(glm::mat4(1),glm::vec3(' + values(node.get('scale', [1, 1, 1])) + '));',
              'globals.push_back(b.parent<0?b.restLocal:globals[b.parent]*b.restLocal);',
              'b.inverseBind=glm::inverse(globals.back()); a.bones.push_back(b); }']
for index, leg in enumerate(data['extras']['legs']):
    lines += [f'a.legs[{index}].joints={{{{'+','.join(map(str,leg['joints']))+'}};',
              f'a.legs[{index}].pole=glm::vec3('+values(leg['pole'])+');',
              f'a.legs[{index}].footOffset=glm::vec3('+values(leg['footOffset'])+');']
lines += ['return a;', '}']
target.write_text('\n'.join(lines)+'\n')
