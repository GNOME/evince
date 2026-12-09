#!/usr/bin/env python3
#
# Copyright (C) 2026 Germán Poo-Caamaño <gpoo@gnome.org>
#
# SPDX-License-Identifier: GPL-2.0-or-later
#
# Writes tagged.pdf and untagged.pdf, two small two-page documents with
# the same contents. tagged.pdf carries a structure tree (headings,
# paragraphs, a figure with alternate text, a list, a link and a
# table); untagged.pdf has none. Only the standard Helvetica font is
# used, so nothing is embedded; the figure is a one-pixel red image.
#
# Usage: generate-fixtures.py [output-directory]

import os
import sys

PAGE_W, PAGE_H = 300, 300


def text(tag, mcid, size, x, y, string, tagged):
    ops = 'BT /F1 %d Tf %d %d Td (%s) Tj ET' % (size, x, y, string)
    if tagged:
        return '/%s <</MCID %d>> BDC %s EMC' % (tag, mcid, ops)
    return ops


def figure(mcid, tagged):
    ops = 'q 60 0 0 60 20 150 cm /Im1 Do Q'
    if tagged:
        return '/Figure <</MCID %d>> BDC %s EMC' % (mcid, ops)
    return ops


def page_contents(tagged):
    page1 = [
        text('H1', 0, 18, 20, 265, 'Tagged Title', tagged),
        text('P', 1, 12, 20, 240, 'First paragraph of text.', tagged),
        figure(2, tagged),
        text('H2', 3, 14, 20, 125, 'Second Section', tagged),
        text('LBody', 4, 12, 30, 105, 'Item one', tagged),
        text('LBody', 5, 12, 30, 90, 'Item two', tagged),
        text('Link', 6, 12, 20, 60, 'Visit example', tagged),
    ]
    page2 = [
        text('P', 0, 12, 20, 265, 'Second page paragraph.', tagged),
        text('H2', 1, 14, 20, 235, 'Appendix', tagged),
        text('TH', 2, 12, 20, 205, 'Name', tagged),
        text('TD', 3, 12, 120, 205, 'Value', tagged),
    ]
    return ['\n'.join(page1), '\n'.join(page2)]


class Writer:
    def __init__(self):
        self.objects = []

    def reserve(self):
        self.objects.append(None)
        return len(self.objects)

    def set(self, num, body):
        self.objects[num - 1] = body

    def add(self, body):
        num = self.reserve()
        self.set(num, body)
        return num

    def write(self, path, root):
        out = bytearray(b'%PDF-1.7\n%\xe2\xe3\xcf\xd3\n')
        offsets = []
        for i, body in enumerate(self.objects):
            offsets.append(len(out))
            out += ('%d 0 obj\n%s\nendobj\n' % (i + 1, body)).encode('latin-1')
        xref = len(out)
        out += ('xref\n0 %d\n' % (len(self.objects) + 1)).encode()
        out += b'0000000000 65535 f \n'
        for off in offsets:
            out += ('%010d 00000 n \n' % off).encode()
        out += ('trailer\n<< /Size %d /Root %d 0 R >>\nstartxref\n%d\n%%%%EOF\n'
                % (len(self.objects) + 1, root, xref)).encode()
        with open(path, 'wb') as f:
            f.write(out)


def stream(data):
    return '<< /Length %d >>\nstream\n%s\nendstream' % (len(data) + 1, data)


def build(path, tagged):
    w = Writer()
    catalog = w.reserve()
    pages = w.reserve()
    font = w.add('<< /Type /Font /Subtype /Type1 /BaseFont /Helvetica '
                 '/Encoding /WinAnsiEncoding >>')
    image = w.add('<< /Type /XObject /Subtype /Image /Width 1 /Height 1 '
                  '/ColorSpace /DeviceRGB /BitsPerComponent 8 /Length 3 >>\n'
                  'stream\n\xff\x00\x00\nendstream')
    contents = [w.add(stream(c)) for c in page_contents(tagged)]
    page1 = w.reserve()
    page2 = w.reserve()
    annot = w.reserve()

    resources = '<< /Font << /F1 %d 0 R >> /XObject << /Im1 %d 0 R >> >>' % (font, image)
    struct_parents = ['', '']
    annots = ''
    if tagged:
        struct_parents = [' /StructParents 0', ' /StructParents 1']
        annots = ' /Annots [%d 0 R]' % annot

    w.set(page1, '<< /Type /Page /Parent %d 0 R /MediaBox [0 0 %d %d] '
          '/Resources %s /Contents %d 0 R%s%s >>'
          % (pages, PAGE_W, PAGE_H, resources, contents[0], struct_parents[0], annots))
    w.set(page2, '<< /Type /Page /Parent %d 0 R /MediaBox [0 0 %d %d] '
          '/Resources %s /Contents %d 0 R%s >>'
          % (pages, PAGE_W, PAGE_H, resources, contents[1], struct_parents[1]))
    w.set(pages, '<< /Type /Pages /Kids [%d 0 R %d 0 R] /Count 2 >>' % (page1, page2))

    if not tagged:
        w.set(annot, '<< /Type /Annot /Subtype /Link /Rect [20 55 100 72] '
              '/Border [0 0 0] /A << /S /URI /URI (https://example.org/) >> >>')
        w.set(catalog, '<< /Type /Catalog /Pages %d 0 R >>' % pages)
        w.write(path, catalog)
        return

    root = w.reserve()
    doc = w.reserve()

    def elem(kind, parent, kids, page=None, extra=''):
        num = w.reserve()
        pg = ' /Pg %d 0 R' % page if page else ''
        w.set(num, '<< /Type /StructElem /S /%s /P %d 0 R%s /K %s%s >>'
              % (kind, parent, pg, kids, extra))
        return num

    h1 = elem('H1', doc, '0', page1)
    p1 = elem('P', doc, '1', page1)
    fig = elem('Figure', doc, '2', page1,
               ' /Alt (A red square)')
    sect = w.reserve()
    h2a = elem('H2', sect, '3', page1)
    lst = w.reserve()
    li1 = w.reserve()
    lb1 = elem('LBody', li1, '4', page1)
    w.set(li1, '<< /Type /StructElem /S /LI /P %d 0 R /K [%d 0 R] >>' % (lst, lb1))
    li2 = w.reserve()
    lb2 = elem('LBody', li2, '5', page1)
    w.set(li2, '<< /Type /StructElem /S /LI /P %d 0 R /K [%d 0 R] >>' % (lst, lb2))
    w.set(lst, '<< /Type /StructElem /S /L /P %d 0 R /K [%d 0 R %d 0 R] >>' % (sect, li1, li2))
    plink = w.reserve()
    link = elem('Link', plink, '[6 << /Type /OBJR /Obj %d 0 R >>]' % annot, page1)
    w.set(plink, '<< /Type /StructElem /S /P /P %d 0 R /K [%d 0 R] >>' % (sect, link))
    p2 = elem('P', sect, '0', page2)
    w.set(sect, '<< /Type /StructElem /S /Sect /P %d 0 R /K [%d 0 R %d 0 R %d 0 R %d 0 R] >>'
          % (doc, h2a, lst, plink, p2))
    h2b = elem('H2', doc, '1', page2)
    table = w.reserve()
    tr = w.reserve()
    th = elem('TH', tr, '2', page2)
    td = elem('TD', tr, '3', page2)
    w.set(tr, '<< /Type /StructElem /S /TR /P %d 0 R /K [%d 0 R %d 0 R] >>' % (table, th, td))
    w.set(table, '<< /Type /StructElem /S /Table /P %d 0 R /K [%d 0 R] >>' % (doc, tr))
    w.set(doc, '<< /Type /StructElem /S /Document /P %d 0 R /Lang (en-US) '
          '/K [%d 0 R %d 0 R %d 0 R %d 0 R %d 0 R %d 0 R] >>'
          % (root, h1, p1, fig, sect, h2b, table))

    w.set(annot, '<< /Type /Annot /Subtype /Link /Rect [20 55 100 72] /Border [0 0 0] '
          '/StructParent 2 /A << /S /URI /URI (https://example.org/) >> >>')
    parent_tree = w.add('<< /Nums [0 [%s] 1 [%s] 2 %d 0 R] >>' % (
        ' '.join('%d 0 R' % e for e in (h1, p1, fig, h2a, lb1, lb2, link)),
        ' '.join('%d 0 R' % e for e in (p2, h2b, th, td)),
        link))
    w.set(root, '<< /Type /StructTreeRoot /K [%d 0 R] /ParentTree %d 0 R '
          '/ParentTreeNextKey 3 >>' % (doc, parent_tree))
    w.set(catalog, '<< /Type /Catalog /Pages %d 0 R /StructTreeRoot %d 0 R '
          '/MarkInfo << /Marked true >> /Lang (en-US) >>' % (pages, root))
    w.write(path, catalog)


def build_order(path):
    """One page whose reading order differs from the content stream, with
    repeated strings, an element in two separate parts and two figures
    two figures with images, a paragraph with an inline figure and text
    in a Div."""
    w = Writer()
    catalog = w.reserve()
    pages = w.reserve()
    font = w.add('<< /Type /Font /Subtype /Type1 /BaseFont /Helvetica '
                 '/Encoding /WinAnsiEncoding >>')
    red = w.add('<< /Type /XObject /Subtype /Image /Width 1 /Height 1 '
                '/ColorSpace /DeviceRGB /BitsPerComponent 8 /Length 3 >>\n'
                'stream\n\xff\x00\x00\nendstream')
    green = w.add('<< /Type /XObject /Subtype /Image /Width 1 /Height 1 '
                  '/ColorSpace /DeviceRGB /BitsPerComponent 8 /Length 3 >>\n'
                  'stream\n\x00\xff\x00\nendstream')
    ops = [
        text('Lbl', 0, 12, 20, 265, '1.', True),
        text('LBody', 1, 12, 40, 265, 'Alpha', True),
        text('Lbl', 2, 12, 20, 245, '1.', True),
        text('LBody', 3, 12, 40, 245, 'Beta', True),
        text('P', 4, 12, 20, 225, 'Gamma', True),
        text('P', 5, 12, 20, 205, 'Middle', True),
        text('P', 6, 12, 20, 185, 'Delta', True),
        '/Figure <</MCID 7>> BDC q 40 0 0 40 20 100 cm /Im1 Do Q EMC',
        '/Figure <</MCID 8>> BDC q 40 0 0 40 150 100 cm /Im2 Do Q EMC',
        text('Div', 12, 12, 20, 60, 'Loose text', True),
        text('P', 9, 12, 20, 40, 'Inline', True),
        '/Figure <</MCID 10>> BDC q 10 0 0 10 60 38 cm /Im1 Do Q EMC',
        text('P', 11, 12, 75, 40, 'image', True),
    ]
    contents = w.add(stream('\n'.join(ops)))
    page = w.reserve()
    w.set(page, '<< /Type /Page /Parent %d 0 R /MediaBox [0 0 %d %d] '
          '/Resources << /Font << /F1 %d 0 R >> /XObject << /Im1 %d 0 R /Im2 %d 0 R >> >> '
          '/Contents %d 0 R /StructParents 0 >>'
          % (pages, PAGE_W, PAGE_H, font, red, green, contents))
    w.set(pages, '<< /Type /Pages /Kids [%d 0 R] /Count 1 >>' % page)

    root = w.reserve()
    doc = w.reserve()
    mcids = {}

    def elem(kind, parent, kids, extra=''):
        num = w.reserve()
        w.set(num, '<< /Type /StructElem /S /%s /P %d 0 R /Pg %d 0 R /K %s%s >>'
              % (kind, parent, page, kids, extra))
        return num

    def leaf(kind, parent, mcid, extra=''):
        num = elem(kind, parent, '%d' % mcid, extra)
        mcids[mcid] = num
        return num

    lst = w.reserve()
    items = []
    # The second item of the list is read first
    for label, body in ((2, 3), (0, 1)):
        li = w.reserve()
        lbl = leaf('Lbl', li, label)
        lbody = leaf('LBody', li, body)
        w.set(li, '<< /Type /StructElem /S /LI /P %d 0 R /K [%d 0 R %d 0 R] >>'
              % (lst, lbl, lbody))
        items.append(li)
    w.set(lst, '<< /Type /StructElem /S /L /P %d 0 R /K [%s] >>'
          % (doc, ' '.join('%d 0 R' % i for i in items)))
    # "Gamma" and "Delta" are one paragraph, with "Middle" between them
    split = elem('P', doc, '[4 6]')
    mcids[4] = mcids[6] = split
    middle = leaf('P', doc, 5)
    # The figures are in the order their images are painted, which is
    # not the order of the image mapping of poppler
    fig_red = leaf('Figure', doc, 7, ' /Alt (Red square)')
    fig_green = leaf('Figure', doc, 8, ' /Alt (Green square)')

    # A paragraph with an inline figure, and text in a Div
    inline = w.reserve()
    icon = leaf('Figure', inline, 10, ' /Alt (Icon)')
    w.set(inline, '<< /Type /StructElem /S /P /P %d 0 R /Pg %d 0 R /K [9 %d 0 R 11] >>'
          % (doc, page, icon))
    mcids[9] = mcids[11] = inline
    div = leaf('Div', doc, 12)

    w.set(doc, '<< /Type /StructElem /S /Document /P %d 0 R '
          '/K [%d 0 R %d 0 R %d 0 R %d 0 R %d 0 R %d 0 R %d 0 R] >>'
          % (root, lst, split, middle, fig_red, fig_green, inline, div))
    parent_tree = w.add('<< /Nums [0 [%s]] >>'
                        % ' '.join('%d 0 R' % mcids[i] for i in range(13)))
    w.set(root, '<< /Type /StructTreeRoot /K [%d 0 R] /ParentTree %d 0 R '
          '/ParentTreeNextKey 1 >>' % (doc, parent_tree))
    w.set(catalog, '<< /Type /Catalog /Pages %d 0 R /StructTreeRoot %d 0 R '
          '/MarkInfo << /Marked true >> >>' % (pages, root))
    w.write(path, catalog)


def main():
    outdir = sys.argv[1] if len(sys.argv) > 1 else os.path.dirname(os.path.abspath(__file__))
    build(os.path.join(outdir, 'tagged.pdf'), True)
    build(os.path.join(outdir, 'untagged.pdf'), False)
    build_order(os.path.join(outdir, 'tagged-order.pdf'))


if __name__ == '__main__':
    main()
