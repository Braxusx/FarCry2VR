"""Check the authored action rows against the notebook note on both canvases."""
from pathlib import Path
import re
import xml.etree.ElementTree as ET


def check(path, actions):
    page = ET.parse(path).find('.//USERDATA[@name="FC2VR_BINDINGS"]/..')
    ys = []
    for i in range(1, actions + 3):  # Apply and Discard occupy the final two rows.
        slot = page.find(f'.//Keyframe[@name="kf_slot_{i:02}"]//ScaleState')
        ys.append(int(slot.attrib['POSITION.y']))
    assert all(b-a == 28 for a, b in zip(ys, ys[1:])), (path, ys)
    note = page.find('.//Keyframe[@name="note_idle"]')
    rect = note.find('.//TextState').attrib
    lines = page.find('.//Text').attrib['STRING'].splitlines()
    top, bottom = int(rect['TOP']), int(rect['BOTTOM'])
    assert ys[-1] + 28 <= top, (path, ys[-1], top)
    assert top + int(rect['HEIGHT']) + (len(lines)-1)*int(rect['LEADING']) <= bottom
    print(f'{path.name} fits {len(ys)} rows, final row at {ys[-1]}, note at {top}..{bottom}')


if __name__ == '__main__':
    mod = Path(__file__).resolve().parents[1] / 'mod'
    model = (mod/'src/common/notebook_model.h').read_text(encoding='utf-8')
    actions = len(re.findall(r'\{Id::\w+,\s*Page::Bindings,', model))
    assert actions == 15
    for layout in ('fc2vr.mgb.xml', 'fc2vr_widescreen.mgb.xml'):
        check(mod/'assets/notebook'/layout, actions)
