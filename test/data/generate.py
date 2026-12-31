#!/usr/bin/env python3
#
# Generates the small test documents used by test/test-ev-*.c.
#
# The generated files are committed, so the test suite does not need any
# of the tools used here.  Run it from any directory:
#
#   python3 test/data/generate.py
#
# Requirements: pycairo, Pillow, qpdf, DjVuLibre (c44, djvm, djvused),
# TeX (tex) and Python's zipfile and tarfile modules.
#
# Every "shapes" document has the same first page, of 200x300 points:
# a white background with a red square at the top left, a green square
# at the top right and a blue square at the bottom right.  The bottom left
# quarter is white.  Raster formats use 1 pixel per point (72 dpi).

import codecs
import io
import os
import shutil
import struct
import subprocess
import tarfile
import tempfile
import zipfile
import zlib

import cairo
from PIL import Image, ImageDraw, PngImagePlugin

DATA_DIR = os.path.dirname(os.path.abspath(__file__))

WIDTH = 200
HEIGHT = 300

RED = (255, 0, 0)
GREEN = (0, 255, 0)
BLUE = (0, 0, 255)
GREY = (128, 128, 128)

SQUARES = [
    (RED, (20, 20, 80, 80)),
    (GREEN, (120, 20, 180, 80)),
    (BLUE, (120, 220, 180, 280)),
]

PAGE_TEXT = ['Evince page one', 'Evince page two']


def out(name):
    return os.path.join(DATA_DIR, name)


def cairo_draw_page(cr, index):
    cr.set_source_rgb(1, 1, 1)
    cr.paint()

    if index == 0:
        for colour, (x0, y0, x1, y1) in SQUARES:
            cr.set_source_rgb(*[c / 255 for c in colour])
            cr.rectangle(x0, y0, x1 - x0, y1 - y0)
            cr.fill()
    else:
        cr.set_source_rgb(*[c / 255 for c in GREY])
        cr.rectangle(50, 100, 100, 100)
        cr.fill()

    cr.set_source_rgb(0, 0, 0)
    cr.select_font_face('Sans')
    cr.set_font_size(12)
    cr.move_to(20, 150 if index == 0 else 60)
    cr.show_text(PAGE_TEXT[index])


def pil_page(index, scale=1):
    img = Image.new('RGB', (WIDTH * scale, HEIGHT * scale), (255, 255, 255))
    draw = ImageDraw.Draw(img)
    if index == 0:
        for colour, box in SQUARES:
            draw.rectangle([v * scale for v in box[:2]] +
                           [v * scale - 1 for v in box[2:]], fill=colour)
    else:
        draw.rectangle([50 * scale, 100 * scale,
                        150 * scale - 1, 200 * scale - 1], fill=GREY)
    return img


def make_pdf():
    path = out('shapes.pdf')
    surface = cairo.PDFSurface(path, WIDTH, HEIGHT)
    surface.set_metadata(cairo.PDFMetadata.TITLE, 'Evince test document')
    surface.set_metadata(cairo.PDFMetadata.AUTHOR, 'Evince developers')
    surface.set_metadata(cairo.PDFMetadata.SUBJECT, 'Shapes')
    surface.set_metadata(cairo.PDFMetadata.KEYWORDS, 'evince, test')
    surface.set_metadata(cairo.PDFMetadata.CREATOR, 'generate.py')
    surface.set_metadata(cairo.PDFMetadata.CREATE_DATE, '2026-01-01T00:00:00Z')
    surface.set_metadata(cairo.PDFMetadata.MOD_DATE, '2026-01-01T00:00:00Z')
    cr = cairo.Context(surface)

    for index in range(2):
        surface.set_page_label('Cover' if index == 0 else 'Body')
        cairo_draw_page(cr, index)
        if index == 0:
            cr.tag_begin(cairo.TAG_LINK, "dest='second'")
            cr.move_to(20, 190)
            cr.show_text('Go to page two')
            cr.tag_end(cairo.TAG_LINK)
        else:
            cr.tag_begin(cairo.TAG_DEST, "name='second'")
            cr.tag_end(cairo.TAG_DEST)
        surface.add_outline(cairo.PDF_OUTLINE_ROOT,
                            'Chapter %d' % (index + 1),
                            'page=%d pos=[0 0]' % (index + 1), 0)
        cr.show_page()
    surface.finish()


def make_password_pdf():
    subprocess.run(['qpdf', '--encrypt', 'evince', 'owner-evince', '256',
                    '--', out('shapes.pdf'), out('test-password.pdf')],
                   check=True)


def make_ps():
    def rect(colour, box):
        x0, y0, x1, y1 = box
        r, g, b = [c / 255 for c in colour]
        return '%g %g %g setrgbcolor %d %d %d %d rectfill' % (
            r, g, b, x0, HEIGHT - y1, x1 - x0, y1 - y0)

    pages = [
        [rect(c, b) for c, b in SQUARES],
        [rect(GREY, (50, 100, 150, 200))],
    ]
    with open(out('shapes.ps'), 'w') as f:
        f.write('%%!PS-Adobe-3.0\n'
                '%%%%Title: Evince test document\n'
                '%%%%BoundingBox: 0 0 %d %d\n'
                '%%%%DocumentMedia: shapes %d %d 0 () ()\n'
                '%%%%Pages: %d\n'
                '%%%%EndComments\n'
                '%%%%BeginSetup\n'
                '<< /PageSize [%d %d] >> setpagedevice\n'
                '%%%%EndSetup\n' % (WIDTH, HEIGHT, WIDTH, HEIGHT, len(pages),
                                     WIDTH, HEIGHT))
        for index, ops in enumerate(pages):
            f.write('%%%%Page: %d %d\n' % (index + 1, index + 1))
            f.write('\n'.join(ops) + '\nshowpage\n')
        f.write('%%Trailer\n%%EOF\n')


def make_descend_no_pages_ps():
    # libspectre up to 0.2.12 says that it has one page, but cannot get it
    with open(out('descend-no-pages.ps'), 'w') as f:
        f.write('%%!PS-Adobe-3.0\n'
                '%%%%BoundingBox: 0 0 %d %d\n'
                '%%%%PageOrder: Descend\n'
                '%%%%EndComments\n'
                'showpage\n'
                '%%%%EOF\n' % (WIDTH, HEIGHT))


def make_tiff():
    pages = [pil_page(i) for i in range(2)]
    pages[0].save(out('shapes.tiff'), save_all=True, append_images=pages[1:],
                  compression='tiff_adobe_deflate', dpi=(72, 72))


def make_cbz():
    with zipfile.ZipFile(out('shapes.cbz'), 'w', zipfile.ZIP_STORED) as z:
        # Natural sort order must put page-2 before page-10.
        for index, name in enumerate(['page-2.png', 'page-10.png']):
            buf = io.BytesIO()
            pil_page(index).convert('P', palette=Image.ADAPTIVE,
                                    colors=8).save(buf, 'PNG', optimize=True)
            z.writestr(name, buf.getvalue())


def make_djvu():
    tmp = tempfile.mkdtemp()
    try:
        pages = []
        for index in range(2):
            ppm = os.path.join(tmp, 'p%d.ppm' % index)
            djvu = os.path.join(tmp, 'p%d.djvu' % index)
            pil_page(index, 2).save(ppm)
            subprocess.run(['c44', '-dpi', '144', '-slice', '74+10+10',
                            ppm, djvu], check=True)
            words = PAGE_TEXT[index].split()
            x = 40
            txt = []
            for word in words:
                w = len(word) * 14
                txt.append('(word %d 280 %d 304 "%s")' % (x, x + w, word))
                x += w + 10
            sexpr = '(page 0 0 400 600 (line 40 280 %d 304 %s))' % (
                x, ' '.join(txt))
            txtfile = os.path.join(tmp, 'p%d.txt' % index)
            with open(txtfile, 'w') as f:
                f.write(sexpr)
            subprocess.run(['djvused', djvu, '-e',
                            'select 1; set-txt %s' % txtfile, '-s'],
                           check=True)
            pages.append(djvu)
        subprocess.run(['djvm', '-c', out('shapes.djvu')] + pages, check=True)
    finally:
        shutil.rmtree(tmp)


DVI_TEX = r'''
\nopagenumbers
\hsize=200pt \vsize=300pt
\parindent=0pt \topskip=0pt \parskip=0pt
\baselineskip=0pt \lineskip=0pt \lineskiplimit=0pt
\def\square#1#2#3{\special{color push rgb #1}%
  \rlap{\kern#2pt\lower#3pt\hbox{\vrule width 60pt height 0pt depth 60pt}}%
  \special{color pop}}
\shipout\vbox to 300pt{\hbox to 200pt{%
  \square{1 0 0}{20}{20}\square{0 1 0}{120}{20}\square{0 0 1}{120}{220}\hfil}%
  \vfil}
\shipout\vbox to 300pt{\hbox to 200pt{%
  \square{0.5 0.5 0.5}{50}{100}\hfil}\vfil}
\end
'''


def make_dvi():
    tmp = tempfile.mkdtemp()
    try:
        with open(os.path.join(tmp, 'shapes.tex'), 'w') as f:
            f.write(DVI_TEX)
        subprocess.run(['tex', '-interaction=nonstopmode', 'shapes.tex'],
                       cwd=tmp, check=True, stdout=subprocess.DEVNULL)
        shutil.copy(os.path.join(tmp, 'shapes.dvi'), out('shapes.dvi'))
    finally:
        shutil.rmtree(tmp)


# Color specials without all their components, as in
# \special{color push rgb}: the squares are dark red (rgb 0.5), black
# (rgb), black (hsb) and white (cmyk)
DVI_COLOR_TEX = r'''
\nopagenumbers
\hsize=200pt \vsize=300pt
\parindent=0pt \topskip=0pt \parskip=0pt
\baselineskip=0pt \lineskip=0pt \lineskiplimit=0pt
\def\square#1#2#3{\special{color push #1}%
  \rlap{\kern#2pt\lower#3pt\hbox{\vrule width 60pt height 0pt depth 60pt}}%
  \special{color pop}}
\shipout\vbox to 300pt{\hbox to 200pt{%
  \square{rgb 0.5}{20}{20}\square{rgb}{120}{20}%
  \square{hsb}{20}{220}\square{cmyk}{120}{220}\hfil}%
  \vfil}
\shipout\vbox to 300pt{\hbox to 200pt{%
  \square{hsb 0.5 1 1}{20}{20}\square{rgb 2 -1 nan}{120}{20}%
  \square{cmyk -1 0 1 0}{20}{220}\square{hsb 1.5 2 -1}{120}{220}\hfil}%
  \vfil}
\end
'''


def make_dvi_color_specials():
    tmp = tempfile.mkdtemp()
    try:
        with open(os.path.join(tmp, 'color-specials.tex'), 'w') as f:
            f.write(DVI_COLOR_TEX)
        subprocess.run(['tex', '-interaction=nonstopmode', 'color-specials.tex'],
                       cwd=tmp, check=True, stdout=subprocess.DEVNULL)
        shutil.copy(os.path.join(tmp, 'color-specials.dvi'),
                    out('color-specials.dvi'))
    finally:
        shutil.rmtree(tmp)


# A figure that is only found from the directory of the document
FIGURE_TEX = r'''
\nopagenumbers
\parindent=0pt \topskip=0pt
\shipout\vbox{\kern100pt\hbox{\special{psfile=test-figure.eps}}}
\end
'''

FIGURE_EPS = '''%!PS-Adobe-3.0 EPSF-3.0
%%BoundingBox: 0 0 100 100
1 0 0 setrgbcolor
0 0 100 100 rectfill
showpage
%%EOF
'''


def make_dvi_figure():
    with open(out('test-figure.eps'), 'w') as f:
        f.write(FIGURE_EPS)
    tmp = tempfile.mkdtemp()
    try:
        with open(os.path.join(tmp, 'test-figure.tex'), 'w') as f:
            f.write(FIGURE_TEX)
        subprocess.run(['tex', '-interaction=nonstopmode', 'test-figure.tex'],
                       cwd=tmp, check=True, stdout=subprocess.DEVNULL)
        shutil.copy(os.path.join(tmp, 'test-figure.dvi'),
                    out('test-figure.dvi'))
    finally:
        shutil.rmtree(tmp)


def tex_font_def(name):
    # fnt_def1: number, checksum, scale and design size (10pt), and name
    return struct.pack('>BBIIIBB', 243, 0, 0, 10 << 16, 10 << 16, 0,
                       len(name)) + name


def tex_pk_font():
    # A font of 10pt at 600 dpi, whose only character, "A", is a black
    # square of 8x8 pixels
    data = struct.pack('>BBBIIII', 247, 89, 0, 10 << 20, 0, 544093, 544093)
    data += struct.pack('>BBB', 14 << 4, 8 + 8, ord('A'))
    data += (1 << 19).to_bytes(3, 'big')
    data += struct.pack('>BBBBB', 8, 8, 8, 0, 7) + b'\xff' * 8
    data += b'\xf5'
    return data + b'\xf6' * (-len(data) % 4)


def tex_virtual_font(name):
    # A virtual font whose "A" is the "A" of another font
    data = struct.pack('>BBBII', 247, 202, 0, 0, 10 << 20)
    data += struct.pack('>BBIIIBB', 243, 0, 0, 1 << 20, 10 << 20, 0,
                        len(name)) + name
    data += struct.pack('>BB', 1, ord('A')) + (1 << 19).to_bytes(3, 'big')
    data += b'A\xf8'
    return data + b'\xf8' * (-len(data) % 4)


def tex_dvi(font):
    # One page with an "A" of the given font
    units = struct.pack('>III', 25400000, 473628672, 1000)
    data = struct.pack('>BB', 247, 2) + units + b'\0'
    bop = len(data)
    data += struct.pack('>B10Ii', 139, 1, *[0] * 9, -1)
    data += tex_font_def(font) + b'\xabA\x8c'
    post = len(data)
    data += struct.pack('>BI', 248, bop) + units
    data += struct.pack('>IIHH', 10 << 16, 10 << 16, 1, 1)
    data += tex_font_def(font)
    data += struct.pack('>BIB', 249, post, 2) + b'\xdf' * 4
    return data + b'\xdf' * (-len(data) % 4)


def make_dvi_fonts():
    os.makedirs(out('texfonts'), exist_ok=True)
    files = {
        'texfonts/evfont.600pk': tex_pk_font(),
        'texfonts/cmr10.600pk': tex_pk_font(),
        'texfonts/evvirtual.vf': tex_virtual_font(b'evmissing'),
        'test-font.dvi': tex_dvi(b'evfont'),
        'test-missing-font.dvi': tex_dvi(b'evmissing'),
        'test-missing-subfont.dvi': tex_dvi(b'evvirtual'),
    }
    for name, data in files.items():
        with open(out(name), 'wb') as f:
            f.write(data)


def make_not_an_archive_cbr():
    # Sniffed as a RAR archive, but libarchive cannot open it
    with open(out('not-an-archive.cbr'), 'wb') as f:
        f.write(b'Rar!garbage-not-a-real-rar-archive-at-all')


XPS_CONTENT_TYPES = '''<?xml version="1.0" encoding="UTF-8"?>
<Types xmlns="http://schemas.openxmlformats.org/package/2006/content-types">
<Default Extension="rels" ContentType="application/vnd.openxmlformats-package.relationships+xml"/>
<Default Extension="fdseq" ContentType="application/vnd.ms-package.xps-fixeddocumentsequence+xml"/>
<Default Extension="fdoc" ContentType="application/vnd.ms-package.xps-fixeddocument+xml"/>
<Default Extension="fpage" ContentType="application/vnd.ms-package.xps-fixedpage+xml"/>
</Types>'''

XPS_RELS = '''<?xml version="1.0" encoding="UTF-8"?>
<Relationships xmlns="http://schemas.openxmlformats.org/package/2006/relationships">
<Relationship Id="R0" Type="http://schemas.microsoft.com/xps/2005/06/fixedrepresentation" Target="/FixedDocSeq.fdseq"/>
</Relationships>'''

XPS_FDSEQ = '''<?xml version="1.0" encoding="UTF-8"?>
<FixedDocumentSequence xmlns="http://schemas.microsoft.com/xps/2005/06">
<DocumentReference Source="/Documents/1/FixedDoc.fdoc"/>
</FixedDocumentSequence>'''

XPS_FDOC = '''<?xml version="1.0" encoding="UTF-8"?>
<FixedDocument xmlns="http://schemas.microsoft.com/xps/2005/06">
<PageContent Source="/Documents/1/Pages/1.fpage"/>
<PageContent Source="/Documents/1/Pages/2.fpage"/>
</FixedDocument>'''


def xps_rect(colour, box):
    x0, y0, x1, y1 = box
    return ('<Path Fill="#FF%02X%02X%02X" Data="M %d,%d L %d,%d %d,%d %d,%d Z"/>'
            % (colour + (x0, y0, x1, y0, x1, y1, x0, y1)))


def make_xps():
    pages = [
        [xps_rect(c, b) for c, b in SQUARES],
        [xps_rect(GREY, (50, 100, 150, 200))],
    ]
    with zipfile.ZipFile(out('shapes.xps'), 'w', zipfile.ZIP_DEFLATED) as z:
        z.writestr('[Content_Types].xml', XPS_CONTENT_TYPES)
        z.writestr('_rels/.rels', XPS_RELS)
        z.writestr('FixedDocSeq.fdseq', XPS_FDSEQ)
        z.writestr('Documents/1/FixedDoc.fdoc', XPS_FDOC)
        for index, paths in enumerate(pages):
            z.writestr('Documents/1/Pages/%d.fpage' % (index + 1),
                       '<?xml version="1.0" encoding="UTF-8"?>\n'
                       '<FixedPage xmlns="http://schemas.microsoft.com/xps/2005/06" '
                       'Width="%d" Height="%d" xml:lang="en">\n'
                       '<Path Fill="#FFFFFFFF" Data="M 0,0 L %d,0 %d,%d 0,%d Z"/>\n'
                       '%s\n</FixedPage>' % (WIDTH, HEIGHT, WIDTH, WIDTH,
                                             HEIGHT, HEIGHT, '\n'.join(paths)))


class PDFWriter:
    """Minimal PDF writer for features cairo cannot produce."""

    def __init__(self):
        self.objects = []

    def add(self, body):
        if isinstance(body, str):
            body = body.encode('latin-1')
        self.objects.append(body)
        return len(self.objects)

    def reserve(self):
        self.objects.append(None)
        return len(self.objects)

    def set(self, num, body):
        if isinstance(body, str):
            body = body.encode('latin-1')
        self.objects[num - 1] = body

    def stream(self, dictionary, data):
        if isinstance(data, str):
            data = data.encode('latin-1')
        return self.add(b'<< %s /Length %d >>\nstream\n%s\nendstream'
                        % (dictionary.encode('latin-1'), len(data), data))

    def write(self, path, root):
        buf = io.BytesIO()
        buf.write(b'%PDF-1.7\n%\xe2\xe3\xcf\xd3\n')
        offsets = []
        for num, body in enumerate(self.objects, 1):
            offsets.append(buf.tell())
            buf.write(b'%d 0 obj\n%s\nendobj\n' % (num, body))
        xref = buf.tell()
        buf.write(b'xref\n0 %d\n0000000000 65535 f \n' % (len(self.objects) + 1))
        for offset in offsets:
            buf.write(b'%010d 00000 n \n' % offset)
        buf.write(b'trailer\n<< /Size %d /Root %d 0 R >>\nstartxref\n%d\n%%%%EOF\n'
                  % (len(self.objects) + 1, root, xref))
        with open(path, 'wb') as f:
            f.write(buf.getvalue())


def make_features_pdf():
    w = PDFWriter()
    catalog = w.reserve()
    pages = w.reserve()
    page = w.reserve()
    font = w.add('<< /Type /Font /Subtype /Type1 /BaseFont /Helvetica '
                 '/Encoding /WinAnsiEncoding >>')
    content = w.stream('', 'BT /F1 12 Tf 20 260 Td (Features) Tj ET\n'
                           'BT /F1 10 Tf 20 200 Td (Name:) Tj ET\n'
                           'BT /F1 10 Tf 20 160 Td (Agree:) Tj ET')

    note = w.add('<< /Type /Annot /Subtype /Text /Rect [150 250 170 270] '
                 '/Contents (A sticky note) /T (Evince) /NM (note-1) '
                 '/M (D:20260101000000Z) /C [1 1 0] /Name /Comment /F 4 '
                 '/P %d 0 R >>' % page)
    square = w.add('<< /Type /Annot /Subtype /Square /Rect [20 20 80 80] '
                   '/Contents (A square) /T (Evince) /NM (square-1) '
                   '/C [1 0 0] /BS << /W 2 >> /F 4 /P %d 0 R >>' % page)

    text_ap = w.stream('/Type /XObject /Subtype /Form /BBox [0 0 100 20] '
                       '/Resources << /Font << /F1 %d 0 R >> >>' % font,
                       '/Tx BMC BT /F1 10 Tf 2 6 Td (Evince) Tj ET EMC')
    text_field = w.add('<< /Type /Annot /Subtype /Widget /FT /Tx /T (name) '
                       '/V (Evince) /DA (/F1 10 Tf 0 g) /Rect [70 195 170 215] '
                       '/F 4 /P %d 0 R /AP << /N %d 0 R >> >>'
                       % (page, text_ap))
    on_ap = w.stream('/Type /XObject /Subtype /Form /BBox [0 0 15 15]',
                     '0 g 3 3 9 9 re f')
    off_ap = w.stream('/Type /XObject /Subtype /Form /BBox [0 0 15 15]', '')
    check_field = w.add('<< /Type /Annot /Subtype /Widget /FT /Btn /T (agree) '
                        '/V /Yes /AS /Yes /Rect [70 155 85 170] /F 4 '
                        '/P %d 0 R /AP << /N << /Yes %d 0 R /Off %d 0 R >> >> '
                        '>>' % (page, on_ap, off_ap))

    file_data = 'Hello, Evince!\n'
    embedded = w.stream('/Type /EmbeddedFile /Subtype /text#2Fplain '
                        '/Params << /Size %d >>' % len(file_data), file_data)
    filespec = w.add('<< /Type /Filespec /F (hello.txt) /UF (hello.txt) '
                     '/Desc (A text attachment) /EF << /F %d 0 R >> >>'
                     % embedded)

    w.set(page, '<< /Type /Page /Parent %d 0 R /MediaBox [0 0 %d %d] '
                '/Resources << /Font << /F1 %d 0 R >> >> /Contents %d 0 R '
                '/Annots [%d 0 R %d 0 R %d 0 R %d 0 R] >>'
                % (pages, WIDTH, HEIGHT, font, content,
                   note, square, text_field, check_field))
    w.set(pages, '<< /Type /Pages /Kids [%d 0 R] /Count 1 >>' % page)
    w.set(catalog, '<< /Type /Catalog /Pages %d 0 R '
                   '/AcroForm << /Fields [%d 0 R %d 0 R] '
                   '/DR << /Font << /F1 %d 0 R >> >> /DA (/F1 10 Tf 0 g) >> '
                   '/Names << /EmbeddedFiles << /Names [(hello.txt) %d 0 R] >> >> '
                   '>>' % (pages, text_field, check_field, font, filespec))
    w.write(out('test-features.pdf'), catalog)


def make_more_pdf():
    w = PDFWriter()
    catalog = w.reserve()
    pages = w.reserve()
    page1 = w.reserve()
    page2 = w.reserve()
    font = w.add('<< /Type /Font /Subtype /Type1 /BaseFont /Helvetica '
                 '/Encoding /WinAnsiEncoding >>')
    # 2x2 pixels: red, green / blue, white
    image = w.stream('/Type /XObject /Subtype /Image /Width 2 /Height 2 '
                     '/ColorSpace /DeviceRGB /BitsPerComponent 8',
                     b'\xff\x00\x00\x00\xff\x00\x00\x00\xff\xff\xff\xff')
    ocg_on = w.add('<< /Type /OCG /Name (Visible layer) >>')
    ocg_off = w.add('<< /Type /OCG /Name (Hidden layer) >>')

    content1 = w.stream('', 'BT /F1 12 Tf 20 270 Td (Fonts and forms) Tj ET\n'
                            'q 50 0 0 50 130 200 cm /Im1 Do Q\n'
                            '/OC /OC1 BDC 0 0 1 rg 20 20 40 40 re f EMC\n'
                            '/OC /OC2 BDC 1 0 0 rg 80 20 40 40 re f EMC')
    content2 = w.stream('', 'BT /F1 12 Tf 20 100 Td (Second page) Tj ET')

    def field(body):
        return w.add('<< /Type /Annot /Subtype /Widget /F 4 /P %d 0 R '
                     '/DA (/F1 10 Tf 0 g) %s >>' % (page1, body))

    fields = [
        # Editable combo box
        field('/FT /Ch /Ff 393216 /T (colour) /Opt [(Red) (Green) (Blue)] '
              '/V (Green) /Rect [20 230 100 245]'),
        # Multiple selection list box
        field('/FT /Ch /Ff 2097152 /T (fruits) '
              '/Opt [(Apple) (Banana) (Cherry)] /V [(Apple) (Cherry)] '
              '/I [0 2] /Rect [110 200 180 245]'),
        # Multi-line text field with a maximum length and a tooltip
        field('/FT /Tx /Ff 4096 /T (comment) /TU (Comment field) '
              '/MaxLen 40 /V (Hello) /Rect [20 170 100 190]'),
        field('/FT /Tx /Ff 8192 /T (secret) /Rect [20 150 100 165]'),
        field('/FT /Tx /Ff 1 /T (fixed) /V (Fixed) /Rect [20 130 100 145]'),
        # Push button that resets the comment field
        field('/FT /Btn /Ff 65536 /T (reset) /Rect [110 150 180 165] '
              '/A << /S /ResetForm /Fields [(comment)] /Flags 0 >>'),
    ]

    def link(rect, action):
        return w.add('<< /Type /Annot /Subtype /Link /Border [0 0 0] '
                     '/Rect [%s] %s >>' % (rect, action))

    links = [
        link('20 100 60 110', '/A << /S /URI /URI (https://www.gnome.org/) >>'),
        link('70 100 110 110', '/A << /S /Launch /F (run.sh) >>'),
        link('120 100 160 110', '/A << /S /Named /N /NextPage >>'),
        link('20 85 60 95', '/A << /S /GoToR /F (other.pdf) /D [0 /Fit] >>'),
        link('70 85 110 95', '/Dest [%d 0 R /XYZ 10 150 2]' % page2),
        link('120 85 160 95', '/Dest [%d 0 R /FitH 100]' % page2),
        link('20 70 60 80', '/Dest [%d 0 R /FitR 10 20 110 120]' % page2),
        link('70 70 110 80', '/A << /S /SetOCGState /State [/Toggle %d 0 R] >>'
             % ocg_off),
        link('120 70 160 80', '/Dest [%d 0 R /FitV 30]' % page1),
    ]

    annots = ' '.join('%d 0 R' % n for n in fields + links)
    w.set(page1, '<< /Type /Page /Parent %d 0 R /MediaBox [0 0 %d %d] '
                 '/Resources << /Font << /F1 %d 0 R >> '
                 '/XObject << /Im1 %d 0 R >> '
                 '/Properties << /OC1 %d 0 R /OC2 %d 0 R >> >> '
                 '/Contents %d 0 R /Annots [%s] /Dur 3 '
                 '/Trans << /Type /Trans /S /Wipe /D 1.5 /Di 90 >> >>'
                 % (pages, WIDTH, HEIGHT, font, image, ocg_on, ocg_off,
                    content1, annots))
    w.set(page2, '<< /Type /Page /Parent %d 0 R /MediaBox [0 0 %d %d] '
                 '/Resources << /Font << /F1 %d 0 R >> >> /Contents %d 0 R '
                 '/Trans << /Type /Trans /S /Split /Dm /V /M /O /D 2 >> >>'
                 % (pages, HEIGHT, WIDTH, font, content2))
    w.set(pages, '<< /Type /Pages /Kids [%d 0 R %d 0 R] /Count 2 >>'
          % (page1, page2))
    w.set(catalog, '<< /Type /Catalog /Pages %d 0 R '
                   '/OCProperties << /OCGs [%d 0 R %d 0 R] '
                   '/D << /Order [%d 0 R %d 0 R] /OFF [%d 0 R] >> >> '
                   '/AcroForm << /Fields [%s] /DR << /Font << /F1 %d 0 R >> >> '
                   '/DA (/F1 10 Tf 0 g) >> >>'
                   % (pages, ocg_on, ocg_off, ocg_on, ocg_off, ocg_off,
                      ' '.join('%d 0 R' % n for n in fields), font))
    w.write(out('test-more.pdf'), catalog)


def make_layers_pdf():
    w = PDFWriter()
    catalog = w.reserve()
    pages = w.reserve()
    page = w.reserve()
    names = ['Parent', 'Child <one> & co', 'Child two', 'Option A',
             'Option B']
    ocgs = [w.add('<< /Type /OCG /Name (%s) >>' % name) for name in names]
    parent, one, two, opt_a, opt_b = ocgs
    # Squares of 30 points, top left at (20, 30), (60, 30), (100, 30),
    # (140, 30) and (20, 90)
    colours = ['0.5 g', '1 0 0 rg', '0 1 0 rg', '0 0 1 rg', '1 1 0 rg']
    boxes = ['20 240', '60 240', '100 240', '140 240', '20 180']
    content = w.stream('', '\n'.join(
        '/OC /OC%d BDC %s %s 30 30 re f EMC' % (i, colours[i], boxes[i])
        for i in range(len(ocgs))))

    def link(rect, state):
        return w.add('<< /Type /Annot /Subtype /Link /Border [0 0 0] '
                     '/Rect [%s] /A << /S /SetOCGState /State [%s] >> >>'
                     % (rect, state))

    links = [
        link('20 20 60 40', '/ON %d 0 R' % opt_b),
        link('70 20 110 40', '/OFF %d 0 R /Toggle %d 0 R %d 0 R'
             % (one, parent, two)),
    ]
    outlines = w.reserve()
    items = [w.reserve(), w.reserve()]
    w.set(items[0], '<< /Title (Show an option) /Parent %d 0 R /Next %d 0 R '
                    '/A << /S /SetOCGState /State [/ON %d 0 R] >> >>'
                    % (outlines, items[1], opt_b))
    w.set(items[1], '<< /Title (Toggle a child) /Parent %d 0 R /Prev %d 0 R '
                    '/A << /S /SetOCGState /State [/Toggle %d 0 R] >> >>'
                    % (outlines, items[0], two))
    w.set(outlines, '<< /Type /Outlines /First %d 0 R /Last %d 0 R /Count 2 >>'
                    % tuple(items))
    properties = ' '.join('/OC%d %d 0 R' % (i, n) for i, n in enumerate(ocgs))
    w.set(page, '<< /Type /Page /Parent %d 0 R /MediaBox [0 0 %d %d] '
                '/Resources << /Properties << %s >> >> /Contents %d 0 R '
                '/Annots [%s] >>'
                % (pages, WIDTH, HEIGHT, properties, content,
                   ' '.join('%d 0 R' % n for n in links)))
    w.set(pages, '<< /Type /Pages /Kids [%d 0 R] /Count 1 >>' % page)
    w.set(catalog, '<< /Type /Catalog /Pages %d 0 R /Outlines %d 0 R '
                   '/OCProperties << /OCGs [%s] '
                   '/D << /Order [%d 0 R [%d 0 R %d 0 R] '
                   '[(Options) %d 0 R %d 0 R]] '
                   '/RBGroups [[%d 0 R %d 0 R]] /OFF [%d 0 R %d 0 R] >> >> >>'
                   % (pages, outlines, ' '.join('%d 0 R' % n for n in ocgs),
                      parent, one, two, opt_a, opt_b, opt_a, opt_b,
                      two, opt_b))
    w.write(out('test-layers.pdf'), catalog)


def make_transitions_pdf():
    w = PDFWriter()
    catalog = w.reserve()
    pages = w.reserve()
    font = w.add('<< /Type /Font /Subtype /Type1 /BaseFont /Helvetica '
                 '/Encoding /WinAnsiEncoding >>')
    transitions = [
        '',
        '/S /Split /Dm /H /M /I',
        '/S /Split /Dm /V /M /O',
        '/S /Blinds /Dm /H',
        '/S /Box /M /O',
        '/S /Wipe /Di 0',
        '/S /Dissolve',
        '/S /Glitter /Di 270',
        '/S /Fly /Di 0 /SS 0.5',
        '/S /Push /Di 0',
        '/S /Cover /Di 270',
        '/S /Uncover /Di 0',
        '/S /Fade',
        '/S /Wipe /Di 90',
        '/S /Push /Di 270',
        '/S /Cover /Di 90',
        '/S /Uncover /Di 180',
        '/S /Glitter /Di 315',
        '/S /Fly /Di 90 /SS 0.5 /M /O',
    ]
    colours = ['1 0 0', '0 0.6 0', '0 0 1', '0.9 0.6 0', '0.6 0 0.6',
               '0 0.6 0.6', '0.5 0.5 0.5']
    kids = []
    for index, transition in enumerate(transitions):
        # A coloured page with a black bar at the top left and its number
        content = w.stream('', '%s rg 0 0 %d %d re f\n'
                               '0 g 10 %d 60 20 re f\n'
                               'BT /F1 40 Tf 1 g 60 140 Td (%d) Tj ET'
                           % (colours[index % len(colours)], WIDTH, HEIGHT,
                              HEIGHT - 30, index + 1))
        trans = ('/Trans << /Type /Trans /D 1 %s >> ' % transition
                 if transition else '')
        kids.append(w.add('<< /Type /Page /Parent %d 0 R '
                          '/MediaBox [0 0 %d %d] '
                          '/Resources << /Font << /F1 %d 0 R >> >> '
                          '/Contents %d 0 R %s>>'
                          % (pages, WIDTH, HEIGHT, font, content, trans)))
    w.set(pages, '<< /Type /Pages /Kids [%s] /Count %d >>'
          % (' '.join('%d 0 R' % k for k in kids), len(kids)))
    w.set(catalog, '<< /Type /Catalog /Pages %d 0 R >>' % pages)
    w.write(out('test-transitions.pdf'), catalog)


DJVU_PAGE_ANT = [
    # Pages are 400x600 pixels at 144 dpi; areas are (x y width height)
    # from the bottom left
    '(maparea "#+1" "Next page" (rect 40 400 100 40))\n'
    '(maparea "https://www.gnome.org/" "GNOME" (rect 240 400 100 40))\n'
    '(maparea "#2" "Page labelled 2" (poly 40 100 140 100 140 160 40 160))\n',
    '(maparea "#-1" "Previous page" (rect 40 400 100 40))\n',
]

DJVU_OUTLINE = ('(bookmarks ("Chapter 1" "#1") '
                '("Chapter 2" "#2" ("Section" "#+1")) ("No link" ""))\n')


def make_links_djvu():
    tmp = tempfile.mkdtemp()
    try:
        target = out('test-links.djvu')
        shutil.copy(out('shapes.djvu'), target)
        script = []
        for index, ant in enumerate(DJVU_PAGE_ANT):
            name = os.path.join(tmp, 'ant%d.txt' % index)
            with open(name, 'w') as f:
                f.write(ant)
            script.append('select %d; set-ant %s' % (index + 1, name))
        outline = os.path.join(tmp, 'outline.txt')
        with open(outline, 'w') as f:
            f.write(DJVU_OUTLINE)
        script.append('select; set-outline %s' % outline)
        subprocess.run(['djvused', target, '-e', '; '.join(script), '-s'],
                       check=True)
    finally:
        shutil.rmtree(tmp)


def make_no_page_info_djvu():
    # Unknown chunks are ignored, so page two has no INFO chunk
    with open(out('shapes.djvu'), 'rb') as f:
        data = f.read()
    index = data.rindex(b'INFO')
    with open(out('test-no-page-info.djvu'), 'wb') as f:
        f.write(data[:index] + b'iNFO' + data[index + 4:])


def make_aniso_tiff():
    # Half the vertical resolution: 200x150 pixels at 72x36 dpi are
    # shown as a 200x300 page
    page = pil_page(0).resize((WIDTH, HEIGHT // 2), Image.NEAREST)
    page.save(out('shapes-aniso.tiff'), compression='tiff_adobe_deflate',
              dpi=(72, 36))


def write_tiff(name, pages, compression=1):
    # Each page is (width, height, bits per sample, samples per pixel,
    # photometric, extra samples, data), in one strip
    data = b''
    ifds = []
    for (width, height, bits, samples, photometric, extra, strip) in pages:
        tags = [(256, 'I', [width]), (257, 'I', [height]),
                (258, 'H', [bits] * samples), (259, 'H', [compression]),
                (262, 'H', [photometric]), (273, 'I', [8 + len(data)]),
                (277, 'H', [samples]), (278, 'I', [height]),
                (279, 'I', [len(strip)]), (284, 'H', [1])]
        if extra:
            tags.append((338, 'H', extra))
        data += strip + b'\0' * (len(strip) % 2)

        entries = b''
        for tag, fmt, values in tags:
            value = struct.pack('<%d%s' % (len(values), fmt), *values)
            if len(value) > 4:
                offset = 8 + len(data)
                data += value + b'\0' * (len(value) % 4)
                value = struct.pack('<I', offset)
            entries += struct.pack('<HHI', tag, {'H': 3, 'I': 4}[fmt],
                                   len(values)) + value.ljust(4, b'\0')
        ifds.append(struct.pack('<H', len(tags)) + entries)

    offset = 8 + len(data)
    with open(out(name), 'wb') as f:
        f.write(struct.pack('<2sHI', b'II', 42, offset) + data)
        for i, ifd in enumerate(ifds):
            offset += len(ifd) + 4
            last = i == len(ifds) - 1
            f.write(ifd + struct.pack('<I', 0 if last else offset))


def make_bad_samples_tiff():
    grey, rgb, cmyk = 1, 2, 5
    alpha = [1]
    write_tiff('test-bad-samples.tiff', [
        (12, 2, 8, 1, cmyk, [], b'\x11' * 24),
        (12, 2, 8, 1, rgb, [], b'\x22' * 24),
        (4, 2, 8, 3, rgb, alpha, b'\x33' * 24),
        (3, 2, 4, 3, rgb, [], b'\xf0\x0f\x00\xff\xa0' * 2),
        (3, 1, 4, 5, cmyk, alpha, b'\x10\x20\x30\x40\xff\x50\x60\x70'),
        (3, 1, 8, 1, grey, alpha, b'\x10\xff\x20'),
    ])


def make_huge_strip_tiff():
    # PackBits, as libtiff splits large strips that are not compressed
    write_tiff('test-huge-strip.tiff',
               [(0x7fffffff, 1000000, 8, 1, 1, [], b'\0')], 32773)


def solid_png(colour, size=(20, 30)):
    buf = io.BytesIO()
    Image.new('RGB', size, colour).convert('P', palette=Image.ADAPTIVE,
                                           colors=2).save(buf, 'PNG')
    return buf.getvalue()


def make_comics():
    # Pages in natural order: p1 (red), p2 (green), p3 (grey, upper-case
    # extension, larger) and p10 (blue).  AppleDouble files and other
    # files are ignored.
    entries = [
        ('img/p10.png', solid_png(BLUE)),
        ('img/p2.png', solid_png(GREEN)),
        ('img/._p4.png', b'AppleDouble'),
        ('readme.txt', b'Not a page\n'),
        ('img/p1.png', solid_png(RED)),
        ('img/p3.PNG', solid_png(GREY, (40, 60))),
    ]
    with zipfile.ZipFile(out('test-order.cbz'), 'w', zipfile.ZIP_STORED) as z:
        for name, data in entries:
            info = zipfile.ZipInfo(name, (2026, 1, 1, 0, 0, 0))
            z.writestr(info, data)

    with tarfile.open(out('test-order.cbt'), 'w', format=tarfile.USTAR_FORMAT) as t:
        for name, data in entries:
            info = tarfile.TarInfo(name)
            info.size = len(data)
            info.mtime = 1767225600
            t.addfile(info, io.BytesIO(data))

    with zipfile.ZipFile(out('test-no-pages.cbz'), 'w', zipfile.ZIP_STORED) as z:
        info = zipfile.ZipInfo('readme.txt', (2026, 1, 1, 0, 0, 0))
        z.writestr(info, b'Not a page\n')


def make_huge_size_cbz():
    # Stored entries with a ZIP64 extra field.  p1.png, larger than the
    # blocks the comics backend reads, declares its size; p2.png declares
    # 2 TiB.
    big = io.BytesIO()
    info = PngImagePlugin.PngInfo()
    info.add_text('Comment', 'x' * 12288)
    Image.new('RGB', (20, 30), RED).save(big, 'PNG', pnginfo=info)
    entries = [
        (b'p1.png', big.getvalue(), len(big.getvalue())),
        (b'p2.png', solid_png(GREEN), 2 << 40),
    ]
    files = directory = b''
    for name, data, size in entries:
        crc = zlib.crc32(data)
        zip64 = struct.pack('<HHQQ', 1, 16, size, len(data))
        header = struct.pack('<HHHHHIIIHH', 45, 0, 0, 0, 0x5c21, crc,
                             0xffffffff, 0xffffffff, len(name), len(zip64))
        directory += (struct.pack('<IH', 0x02014b50, 45) + header +
                      struct.pack('<HHHII', 0, 0, 0, 0, len(files)) +
                      name + zip64)
        files += struct.pack('<I', 0x04034b50) + header + name + zip64 + data
    end = struct.pack('<IHHHHIIH', 0x06054b50, 0, 0, len(entries),
                      len(entries), len(directory), len(files), 0)
    with open(out('test-huge-size.cbz'), 'wb') as f:
        f.write(files + directory + end)


XPS_LINKS_FDOC = """<?xml version="1.0" encoding="UTF-8"?>
<FixedDocument xmlns="http://schemas.microsoft.com/xps/2005/06">
<PageContent Source="/Documents/1/Pages/1.fpage"/>
<PageContent Source="/Documents/1/Pages/2.fpage">
<PageContent.LinkTargets><LinkTarget Name="second"/></PageContent.LinkTargets>
</PageContent>
</FixedDocument>"""


def make_links_xps():
    def link(box, uri):
        x0, y0, x1, y1 = box
        return ('<Path Fill="#FF000000" FixedPage.NavigateUri="%s" '
                'Data="M %d,%d L %d,%d %d,%d %d,%d Z"/>'
                % (uri, x0, y0, x1, y0, x1, y1, x0, y1))

    pages = [
        [link((20, 20, 80, 40), 'https://www.gnome.org/'),
         link((20, 60, 80, 80), '/Documents/1/Pages/2.fpage#second')],
        ['<Path Name="second" Fill="#FF808080" '
         'Data="M 50,100 L 150,100 150,200 50,200 Z"/>',
         link((20, 250, 80, 270), '/Documents/1/FixedDoc.fdoc')],
    ]
    with zipfile.ZipFile(out('test-links.xps'), 'w', zipfile.ZIP_DEFLATED) as z:
        z.writestr('[Content_Types].xml', XPS_CONTENT_TYPES)
        z.writestr('_rels/.rels', XPS_RELS)
        z.writestr('FixedDocSeq.fdseq', XPS_FDSEQ)
        z.writestr('Documents/1/FixedDoc.fdoc', XPS_LINKS_FDOC)
        for index, paths in enumerate(pages):
            z.writestr('Documents/1/Pages/%d.fpage' % (index + 1),
                       '<?xml version="1.0" encoding="UTF-8"?>\n'
                       '<FixedPage xmlns="http://schemas.microsoft.com/xps/2005/06" '
                       'Width="%d" Height="%d" xml:lang="en">\n%s\n</FixedPage>'
                       % (WIDTH, HEIGHT, '\n'.join(paths)))


def make_layout_xps():
    pages = [
        (400, 600, (0, 0, 400, 600)),
        (2112, 816, (0, 0, 1056, 816)),
    ]
    with zipfile.ZipFile(out('layout.xps'), 'w', zipfile.ZIP_DEFLATED) as z:
        z.writestr('[Content_Types].xml', XPS_CONTENT_TYPES)
        z.writestr('_rels/.rels', XPS_RELS)
        z.writestr('FixedDocSeq.fdseq', XPS_FDSEQ)
        z.writestr('Documents/1/FixedDoc.fdoc', XPS_FDOC)
        for index, (width, height, box) in enumerate(pages):
            z.writestr('Documents/1/Pages/%d.fpage' % (index + 1),
                       '<?xml version="1.0" encoding="UTF-8"?>\n'
                       '<FixedPage xmlns="http://schemas.microsoft.com/xps/2005/06" '
                       'Width="%d" Height="%d" xml:lang="en">\n%s\n</FixedPage>'
                       % (width, height, xps_rect(RED, box)))


def make_bad_links_pdf():
    w = PDFWriter()
    catalog = w.reserve()
    pages = w.reserve()
    page = w.reserve()
    content = w.stream('', '')
    # A named destination that does not exist
    missing = w.add('<< /Type /Annot /Subtype /Link /Rect [0 0 100 %d] '
                    '/Border [0 0 0] /Dest (missing) >>' % HEIGHT)
    # An explicit destination to an object that is not a page
    not_page = w.add('<< /Type /Annot /Subtype /Link /Rect [100 0 %d %d] '
                     '/Border [0 0 0] /Dest [%d 0 R /XYZ 0 0 0] >>'
                     % (WIDTH, HEIGHT, content))
    w.set(page, '<< /Type /Page /Parent %d 0 R /MediaBox [0 0 %d %d] '
                '/Contents %d 0 R /Annots [%d 0 R %d 0 R] >>'
                % (pages, WIDTH, HEIGHT, content, missing, not_page))
    w.set(pages, '<< /Type /Pages /Kids [%d 0 R] /Count 1 >>' % page)
    w.set(catalog, '<< /Type /Catalog /Pages %d 0 R '
                   '/Names << /Dests << /Names [(present) [%d 0 R /Fit]] >> >> '
                   '>>' % (pages, page))
    w.write(out('test-bad-links.pdf'), catalog)


def make_bad_xmp_pdf():
    w = PDFWriter()
    catalog = w.reserve()
    pages = w.reserve()
    page = w.reserve()
    content = w.stream('', '')
    # The value of pdf:Producer is not quoted, as in issue #2126
    xmp = ("<?xpacket begin='' id='W5M0MpCehiHzreSzNTczkc9d'?>\n"
           "<x:xmpmeta xmlns:x='adobe:ns:meta/'>\n"
           "<rdf:RDF xmlns:rdf='http://www.w3.org/1999/02/22-rdf-syntax-ns#'>\n"
           "<rdf:Description rdf:about='' "
           "xmlns:pdf='http://ns.adobe.com/pdf/1.3/' pdf:Producer=Evince/>\n"
           "</rdf:RDF>\n</x:xmpmeta>\n<?xpacket end='r'?>")
    metadata = w.stream('/Type /Metadata /Subtype /XML', xmp)
    w.set(page, '<< /Type /Page /Parent %d 0 R /MediaBox [0 0 %d %d] '
                '/Contents %d 0 R >>' % (pages, WIDTH, HEIGHT, content))
    w.set(pages, '<< /Type /Pages /Kids [%d 0 R] /Count 1 >>' % page)
    w.set(catalog, '<< /Type /Catalog /Pages %d 0 R /Metadata %d 0 R >>'
                   % (pages, metadata))
    w.write(out('test-bad-xmp.pdf'), catalog)


def make_outline_newlines_pdf():
    w = PDFWriter()
    catalog = w.reserve()
    pages = w.reserve()
    page = w.reserve()
    outlines = w.reserve()
    content = w.stream('', '')
    # Issue #1911: titles that end with a newline, one with a newline
    # in the middle and one that is only a newline, with a child
    titles = ['(Chapter\\n)', '(Two\\nlines\\r\\n)', '(\\r\\n)']
    items = [w.reserve() for _ in titles]
    child = w.reserve()
    for index, (item, title) in enumerate(zip(items, titles)):
        links = ''
        if index > 0:
            links += ' /Prev %d 0 R' % items[index - 1]
        if index < len(items) - 1:
            links += ' /Next %d 0 R' % items[index + 1]
        if index == len(items) - 1:
            links += ' /First %d 0 R /Last %d 0 R /Count -1' % (child, child)
        w.set(item, '<< /Title %s /Parent %d 0 R%s /Dest [%d 0 R /Fit] >>'
                    % (title, outlines, links, page))
    w.set(child, '<< /Title (Section) /Parent %d 0 R /Dest [%d 0 R /Fit] >>'
                 % (items[-1], page))
    w.set(outlines, '<< /Type /Outlines /First %d 0 R /Last %d 0 R /Count %d >>'
                    % (items[0], items[-1], len(items)))
    w.set(page, '<< /Type /Page /Parent %d 0 R /MediaBox [0 0 %d %d] '
                '/Contents %d 0 R >>' % (pages, WIDTH, HEIGHT, content))
    w.set(pages, '<< /Type /Pages /Kids [%d 0 R] /Count 1 >>' % page)
    w.set(catalog, '<< /Type /Catalog /Pages %d 0 R /Outlines %d 0 R >>'
                   % (pages, outlines))
    w.write(out('test-outline-newlines.pdf'), catalog)


def make_outline_nested_pdf():
    w = PDFWriter()
    catalog = w.reserve()
    pages = w.reserve()
    kids = [w.reserve() for _ in range(3)]
    outlines = w.reserve()
    first, second, child = w.reserve(), w.reserve(), w.reserve()
    content = w.stream('', '')
    w.set(first, '<< /Title (Chapter 1) /Parent %d 0 R /Next %d 0 R '
                 '/First %d 0 R /Last %d 0 R /Count -1 /Dest [%d 0 R /Fit] >>'
                 % (outlines, second, child, child, kids[0]))
    w.set(second, '<< /Title (Chapter 2) /Parent %d 0 R /Prev %d 0 R '
                  '/Dest [%d 0 R /Fit] >>' % (outlines, first, kids[1]))
    w.set(child, '<< /Title (Section) /Parent %d 0 R /Dest [%d 0 R /Fit] >>'
                 % (first, kids[0]))
    w.set(outlines, '<< /Type /Outlines /First %d 0 R /Last %d 0 R /Count 2 >>'
                    % (first, second))
    for kid in kids:
        w.set(kid, '<< /Type /Page /Parent %d 0 R /MediaBox [0 0 %d %d] '
                   '/Contents %d 0 R >>' % (pages, WIDTH, HEIGHT, content))
    w.set(pages, '<< /Type /Pages /Kids [%s] /Count %d >>'
                 % (' '.join('%d 0 R' % kid for kid in kids), len(kids)))
    w.set(catalog, '<< /Type /Catalog /Pages %d 0 R /Outlines %d 0 R >>'
                   % (pages, outlines))
    w.write(out('test-outline-nested.pdf'), catalog)


def make_outline_expand_pdf():
    # Title, page, whether it is open, and children
    outline = [
        ('One <&>', 0, True, [
            ('One A', 1, False, []),
            ('One B', 2, False, [('One B 1', 3, False, [])])]),
        ('Two', 4, False, [
            ('Two A', 5, True, [('Two A 1', 6, False, [])])]),
        ('Three', 7, False, [])]
    w = PDFWriter()
    catalog = w.reserve()
    pages = w.reserve()
    kids = [w.reserve() for _ in range(8)]
    outlines = w.reserve()
    content = w.stream('', '')

    # Returns the first and last object, and the number of visible items
    def add_items(items, parent):
        refs = [w.reserve() for _ in items]
        visible = len(items)
        for i, (title, page, is_open, children) in enumerate(items):
            entry = '<< /Title (%s) /Parent %d 0 R /Dest [%d 0 R /Fit]' \
                    % (title, parent, kids[page])
            if i > 0:
                entry += ' /Prev %d 0 R' % refs[i - 1]
            if i < len(items) - 1:
                entry += ' /Next %d 0 R' % refs[i + 1]
            if children:
                first, last, count = add_items(children, refs[i])
                entry += ' /First %d 0 R /Last %d 0 R /Count %d' \
                         % (first, last, count if is_open else -count)
                if is_open:
                    visible += count
            w.set(refs[i], entry + ' >>')
        return refs[0], refs[-1], visible

    w.set(outlines, '<< /Type /Outlines /First %d 0 R /Last %d 0 R /Count %d >>'
                    % add_items(outline, outlines))
    for kid in kids:
        w.set(kid, '<< /Type /Page /Parent %d 0 R /MediaBox [0 0 %d %d] '
                   '/Contents %d 0 R >>' % (pages, WIDTH, HEIGHT, content))
    w.set(pages, '<< /Type /Pages /Kids [%s] /Count %d >>'
                 % (' '.join('%d 0 R' % kid for kid in kids), len(kids)))
    w.set(catalog, '<< /Type /Catalog /Pages %d 0 R /Outlines %d 0 R >>'
                   % (pages, outlines))
    w.write(out('test-outline-expand.pdf'), catalog)


def make_labels_outline_pdf():
    w = PDFWriter()
    catalog = w.reserve()
    pages = w.reserve()
    outlines = w.reserve()
    item = w.reserve()
    content = w.stream('', '')
    kids = [w.reserve() for _ in range(5)]
    for kid in kids:
        w.set(kid, '<< /Type /Page /Parent %d 0 R /MediaBox [0 0 %d %d] '
                   '/Contents %d 0 R >>' % (pages, WIDTH, HEIGHT, content))
    w.set(item, '<< /Title (Chapter) /Parent %d 0 R /Dest [%d 0 R /Fit] >>'
                % (outlines, kids[0]))
    w.set(outlines, '<< /Type /Outlines /First %d 0 R /Last %d 0 R /Count 1 >>'
                    % (item, item))
    w.set(pages, '<< /Type /Pages /Kids [%s] /Count %d >>'
                 % (' '.join('%d 0 R' % kid for kid in kids), len(kids)))
    # Issue #2123: labels that are neither numbers nor Roman numerals, two
    # with an accent, composed and decomposed, and markup characters
    labels = [(codecs.BOM_UTF16_BE + label.encode('utf-16-be')).hex()
              for label in ('Año <1>', 'An\u0303o <2>')]
    w.set(catalog, '<< /Type /Catalog /Pages %d 0 R /Outlines %d 0 R '
                   '/PageLabels << /Nums [0 << /S /D /P (6-) /St 131 >> '
                   '3 << /P <%s> >> 4 << /P <%s> >>] >> >>'
                   % (pages, outlines, *labels))
    w.write(out('test-labels-outline.pdf'), catalog)


def make_combo_pdf():
    w = PDFWriter()
    catalog = w.reserve()
    pages = w.reserve()
    page = w.reserve()
    font = w.add('<< /Type /Font /Subtype /Type1 /BaseFont /Helvetica >>')
    # A combo box that is not editable: its text can only be chosen
    combo = w.add('<< /Type /Annot /Subtype /Widget /F 4 /P %d 0 R '
                  '/DA (/F1 10 Tf 0 g) /FT /Ch /Ff 131072 /T (colour) '
                  '/Opt [(Red) (Green) (Blue)] /V (Green) '
                  '/Rect [20 230 100 245] >>' % page)
    w.set(page, '<< /Type /Page /Parent %d 0 R /MediaBox [0 0 %d %d] '
                '/Annots [%d 0 R] >>' % (pages, WIDTH, HEIGHT, combo))
    w.set(pages, '<< /Type /Pages /Kids [%d 0 R] /Count 1 >>' % page)
    w.set(catalog, '<< /Type /Catalog /Pages %d 0 R '
                   '/AcroForm << /Fields [%d 0 R] /DR << /Font << /F1 %d 0 R >> >> '
                   '/DA (/F1 10 Tf 0 g) >> >>' % (pages, combo, font))
    w.write(out('test-combo.pdf'), catalog)


def make_dual_sizes_pdf():
    w = PDFWriter()
    catalog = w.reserve()
    pages = w.reserve()
    content = w.stream('', '')
    # A wide first page, shown alone in the default dual layout, and
    # two narrow pages shown side by side
    sizes = [(3 * WIDTH, HEIGHT), (WIDTH, HEIGHT), (WIDTH, HEIGHT)]
    kids = []
    for width, height in sizes:
        kids.append(w.add('<< /Type /Page /Parent %d 0 R /MediaBox [0 0 %d %d] '
                          '/Contents %d 0 R >>' % (pages, width, height, content)))
    w.set(pages, '<< /Type /Pages /Kids [%s] /Count %d >>'
                 % (' '.join('%d 0 R' % kid for kid in kids), len(kids)))
    w.set(catalog, '<< /Type /Catalog /Pages %d 0 R >>' % pages)
    w.write(out('test-dual-sizes.pdf'), catalog)


def make_synctex_refs():
    w = PDFWriter()
    catalog = w.reserve()
    pages = w.reserve()
    content = w.stream('', '')
    kids = []
    for _ in range(3):
        kids.append(w.add('<< /Type /Page /Parent %d 0 R /MediaBox [0 0 %d %d] '
                          '/Contents %d 0 R >>' % (pages, WIDTH, HEIGHT, content)))
    w.set(pages, '<< /Type /Pages /Kids [%s] /Count %d >>'
                 % (' '.join('%d 0 R' % kid for kid in kids), len(kids)))
    w.set(catalog, '<< /Type /Catalog /Pages %d 0 R >>' % pages)
    w.write(out('test-synctex-refs.pdf'), catalog)

    def sp(points):
        return round(points * 65536 * 72.27 / 72)

    def box(line, x, y):
        """A line of text, 100x20 points, with its baseline at (x, y)"""
        size = '%d,%d,0' % (sp(100), sp(20))
        return ('[1,{0}:{1},{2}:{3}\n(1,{0}:{1},{2}:{3}\n'
                'x1,{0}:{4},{2}\n)\n]\n').format(line, sp(x), sp(y), size,
                                                sp(x + 10))

    with open(out('test-synctex-refs.synctex'), 'w') as f:
        f.write('SyncTeX Version:1\nInput:1:main.tex\nOutput:pdf\n'
                'Magnification:1000\nUnit:1\nX Offset:0\nY Offset:0\n'
                'Content:\n')
        # In every sheet, the first child is a reference to a form: one that
        # exists, and one that does not, with and without a sibling
        f.write('<1\n' + box(5, 0, 0) + '>\n')
        # The last node of the last form is a reference to another form
        f.write('<2\n' + box(6, 0, 0) + 'f1:0,0\n>\n')
        f.write('{1\nf1:%d,%d\n' % (sp(20), sp(50)) + box(2, 20, 200) + '}1\n')
        f.write('{2\nf9:0,0\n' + box(3, 20, 200) + '}2\n')
        f.write('{3\nf9:0,0\n}3\n')
        f.write('Postamble:\nCount:3\nPost scriptum:\n')


def make_attachments_pdf():
    w = PDFWriter()
    catalog = w.reserve()
    pages = w.reserve()
    page = w.reserve()
    content = w.stream('', '')
    # (name as a PDF string, description, dates, data)
    files = [
        ('(hello.txt)', '(A text file)',
         "/ModDate (D:20260102030405+01'00') /CreationDate (D:20250101000000Z)",
         b'Hello, Evince!\n'),
        ('(bytes.bin)', None, '', bytes(range(256))),
        ('(empty.txt)', '(Nothing in it)', '', b''),
    ]
    names = []
    for i, (name, desc, dates, data) in enumerate(files):
        embedded = w.stream('/Type /EmbeddedFile /Params << /Size %d %s >>'
                            % (len(data), dates), data)
        filespec = w.add('<< /Type /Filespec /F %s /UF %s %s'
                         '/EF << /F %d 0 R >> >>'
                         % (name, name,
                            '/Desc %s ' % desc if desc else '', embedded))
        names.append('(%02d) %d 0 R' % (i, filespec))
    w.set(page, '<< /Type /Page /Parent %d 0 R /MediaBox [0 0 %d %d] '
                '/Contents %d 0 R >>' % (pages, WIDTH, HEIGHT, content))
    w.set(pages, '<< /Type /Pages /Kids [%d 0 R] /Count 1 >>' % page)
    w.set(catalog, '<< /Type /Catalog /Pages %d 0 R '
                   '/Names << /EmbeddedFiles << /Names [%s] >> >> >>'
                   % (pages, ' '.join(names)))
    w.write(out('test-attachments.pdf'), catalog)


def make_annots_pdf():
    w = PDFWriter()
    catalog = w.reserve()
    pages = w.reserve()
    page = w.reserve()
    font = w.add('<< /Type /Font /Subtype /Type1 /BaseFont /Helvetica '
                 '/Encoding /WinAnsiEncoding >>')
    content = w.stream('', 'BT /F1 12 Tf 20 150 Td (Evince page one) Tj ET')

    file_data = 'Hello, Evince!\n'
    embedded = w.stream('/Type /EmbeddedFile /Subtype /text#2Fplain '
                        '/Params << /Size %d >>' % len(file_data), file_data)
    filespec = w.add('<< /Type /Filespec /F (hello.txt) /UF (hello.txt) '
                     '/Desc (A text attachment) /EF << /F %d 0 R >> >>'
                     % embedded)
    attachment = w.add('<< /Type /Annot /Subtype /FileAttachment '
                       '/Rect [20 250 40 270] /Contents (An attached file) '
                       '/T (Evince) /NM (attachment-1) /C [0 0 1] '
                       '/Name /PushPin /FS %d 0 R /F 4 /P %d 0 R >>'
                       % (filespec, page))
    highlight = w.add('<< /Type /Annot /Subtype /Highlight '
                      '/Rect [18 146 110 162] /QuadPoints [18 162 110 162 18 146 110 146] '
                      '/Contents (A highlight) /T (Evince) /NM (highlight-1) '
                      '/C [1 1 0] /CA 0.5 /F 4 /P %d 0 R >>' % page)
    # The popup is not in /Annots: the backend has no popup annotations
    popup = w.reserve()
    note = w.add('<< /Type /Annot /Subtype /Text /Rect [150 250 170 270] '
                 '/Contents (An open note) /T (Evince) /NM (note-1) '
                 '/C [0 1 0] /Name /Key /Open true /Popup %d 0 R /F 4 '
                 '/P %d 0 R >>' % (popup, page))
    w.set(popup, '<< /Type /Annot /Subtype /Popup /Rect [100 150 190 240] '
                 '/Open true /Parent %d 0 R /P %d 0 R >>' % (note, page))

    w.set(page, '<< /Type /Page /Parent %d 0 R /MediaBox [0 0 %d %d] '
                '/Resources << /Font << /F1 %d 0 R >> >> /Contents %d 0 R '
                '/Annots [%d 0 R %d 0 R %d 0 R] >>'
                % (pages, WIDTH, HEIGHT, font, content,
                   attachment, highlight, note))
    w.set(pages, '<< /Type /Pages /Kids [%d 0 R] /Count 1 >>' % page)
    w.set(catalog, '<< /Type /Catalog /Pages %d 0 R >>' % pages)
    w.write(out('test-annots.pdf'), catalog)


def make_images_pdf():
    w = PDFWriter()
    catalog = w.reserve()
    pages = w.reserve()
    page = w.reserve()
    # 3x2 pixels, so that rows need padding: red, green, blue /
    # (10, 20, 30), (200, 100, 50), white
    pixels = (b'\xff\x00\x00\x00\xff\x00\x00\x00\xff'
              b'\x0a\x14\x1e\xc8\x64\x32\xff\xff\xff')
    opaque = w.stream('/Type /XObject /Subtype /Image /Width 3 /Height 2 '
                      '/ColorSpace /DeviceRGB /BitsPerComponent 8', pixels)
    mask = w.stream('/Type /XObject /Subtype /Image /Width 3 /Height 2 '
                    '/ColorSpace /DeviceGray /BitsPerComponent 8',
                    b'\x00\x01\x80\xc8\xfe\xff')
    alpha = w.stream('/Type /XObject /Subtype /Image /Width 3 /Height 2 '
                     '/ColorSpace /DeviceRGB /BitsPerComponent 8 '
                     '/SMask %d 0 R' % mask, pixels)
    content = w.stream('', 'q 60 0 0 40 20 240 cm /Im1 Do Q\n'
                           'q 60 0 0 40 100 160 cm /Im2 Do Q')
    w.set(page, '<< /Type /Page /Parent %d 0 R /MediaBox [0 0 %d %d] '
                '/Resources << /XObject << /Im1 %d 0 R /Im2 %d 0 R >> >> '
                '/Contents %d 0 R >>'
                % (pages, WIDTH, HEIGHT, opaque, alpha, content))
    w.set(pages, '<< /Type /Pages /Kids [%d 0 R] /Count 1 >>' % page)
    w.set(catalog, '<< /Type /Catalog /Pages %d 0 R >>' % pages)
    w.write(out('test-images.pdf'), catalog)


def make_fonts_pdf():
    w = PDFWriter()
    catalog = w.reserve()
    pages = w.reserve()
    kids = [w.reserve() for i in range(2)]
    standard = w.add('<< /Type /Font /Subtype /Type1 /BaseFont /Helvetica '
                     '/Encoding /WinAnsiEncoding >>')
    # "Ev&Font<Test>", not embedded and not one of the standard 14
    other = w.add('<< /Type /Font /Subtype /TrueType '
                  '/BaseFont /Ev#26Font#3CTest#3E '
                  '/Encoding /MacRomanEncoding >>')
    for kid, font, text in ((kids[0], standard, 'Standard font'),
                            (kids[1], other, 'Missing font')):
        content = w.stream('', 'BT /F1 12 Tf 20 270 Td (%s) Tj ET' % text)
        w.set(kid, '<< /Type /Page /Parent %d 0 R /MediaBox [0 0 %d %d] '
                   '/Resources << /Font << /F1 %d 0 R >> >> /Contents %d 0 R >>'
                   % (pages, WIDTH, HEIGHT, font, content))
    w.set(pages, '<< /Type /Pages /Kids [%s] /Count 2 >>'
          % ' '.join('%d 0 R' % n for n in kids))
    w.set(catalog, '<< /Type /Catalog /Pages %d 0 R >>' % pages)
    w.write(out('test-fonts.pdf'), catalog)


def make_rtl_pdf():
    w = PDFWriter()
    catalog = w.reserve()
    pages = w.reserve()
    # The characters from "a" are the Hebrew letters
    cmap = w.stream('', '/CIDInit /ProcSet findresource begin\n'
                        '12 dict begin\nbegincmap\n'
                        '/CMapName /Hebrew def\n/CMapType 2 def\n'
                        '1 begincodespacerange\n<00> <ff>\n'
                        'endcodespacerange\n'
                        '1 beginbfrange\n<61> <7b> <05d0>\nendbfrange\n'
                        'endcmap\nend\nend')
    latin = w.add('<< /Type /Font /Subtype /Type1 /BaseFont /Helvetica '
                  '/Encoding /WinAnsiEncoding >>')
    hebrew = w.add('<< /Type /Font /Subtype /Type1 /BaseFont /Helvetica '
                   '/Encoding /WinAnsiEncoding /ToUnicode %d 0 R >>' % cmap)
    # Drawn from left to right, so the Hebrew words are backwards
    content = w.stream('', 'BT 20 270 Td /F1 12 Tf (Some words, ) Tj '
                           '/F2 12 Tf (nfma) Tj /F1 12 Tf ( and more) Tj ET\n'
                           'BT 20 250 Td /F2 12 Tf (cba fed) Tj '
                           '/F1 12 Tf ( on the last line) Tj ET')
    kid = w.add('<< /Type /Page /Parent %d 0 R /MediaBox [0 0 %d %d] '
                '/Resources << /Font << /F1 %d 0 R /F2 %d 0 R >> >> '
                '/Contents %d 0 R >>'
                % (pages, WIDTH, HEIGHT, latin, hebrew, content))
    w.set(pages, '<< /Type /Pages /Kids [%d 0 R] /Count 1 >>' % kid)
    w.set(catalog, '<< /Type /Catalog /Pages %d 0 R >>' % pages)
    w.write(out('test-rtl.pdf'), catalog)


def make_transition_timing_pdf():
    w = PDFWriter()
    catalog = w.reserve()
    pages = w.reserve()
    timing = [
        '/Dur 0.5 /Trans << /Type /Trans /S /Fly /SS 0.5 /B true '
        '/Di 270 /D 0.25 >>',
        '/Dur 0 /Trans << /Type /Trans /S /Box /M /O /D 3 >>',
        '',
        # Longer than a day
        '/Dur 100000 /Trans << /Type /Trans /S /Fade /D 1 >>',
    ]
    kids = []
    for extra in timing:
        kids.append(w.add('<< /Type /Page /Parent %d 0 R '
                          '/MediaBox [0 0 %d %d] %s >>'
                          % (pages, WIDTH, HEIGHT, extra)))
    w.set(pages, '<< /Type /Pages /Kids [%s] /Count %d >>'
          % (' '.join('%d 0 R' % n for n in kids), len(kids)))
    w.set(catalog, '<< /Type /Catalog /Pages %d 0 R >>' % pages)
    w.write(out('test-transition-timing.pdf'), catalog)


def make_a11y_pdf():
    w = PDFWriter()
    catalog = w.reserve()
    pages = w.reserve()
    kids = [w.reserve() for i in range(3)]
    font = w.add('<< /Type /Font /Subtype /Type1 /BaseFont /Helvetica '
                 '/Encoding /WinAnsiEncoding >>')
    texts = [['Page one, line one', 'Page one, line two', 'Card:'],
             ['Page two, line one', 'The needle is here', 'Page two, line three'],
             ['Page three, line one', 'Page three, line two', 'Page three, end']]
    # At 179.268, poppler finds "needle" a little higher than the top of
    # its characters, because of rounding (issue #1679)
    heights = [[260, 230, 200], [260, 179.268, 149.268], [260, 230, 200]]
    contents = []
    for lines, ys in zip(texts, heights):
        ops = ''.join('BT /F1 12 Tf 20 %g Td (%s) Tj ET\n' % (y, line)
                      for y, line in zip(ys, lines))
        contents.append(w.stream('', ops))

    # A radio button group with one widget per button, "One" checked
    group = w.reserve()
    off_ap = w.stream('/Type /XObject /Subtype /Form /BBox [0 0 15 15]', '')
    on_ap = w.stream('/Type /XObject /Subtype /Form /BBox [0 0 15 15]',
                     '0 g 3 3 9 9 re f')
    radios = []
    for i, state in enumerate(['One', 'Two', 'Three']):
        x = 70 + i * 30
        radios.append(w.add('<< /Type /Annot /Subtype /Widget /Parent %d 0 R '
                            '/AS /%s /Rect [%d 195 %d 210] /F 4 /P %d 0 R '
                            '/AP << /N << /%s %d 0 R /Off %d 0 R >> >> >>'
                            % (group, state if i == 0 else 'Off', x, x + 15,
                               kids[0], state, on_ap, off_ap)))
    # Radio and NoToggleToOff
    w.set(group, '<< /FT /Btn /Ff 49152 /T (card) /V /One /Kids [%s] >>'
                 % ' '.join('%d 0 R' % n for n in radios))

    for index, (kid, content) in enumerate(zip(kids, contents)):
        annots = (' /Annots [%s]' % ' '.join('%d 0 R' % n for n in radios)
                  if index == 0 else '')
        w.set(kid, '<< /Type /Page /Parent %d 0 R /MediaBox [0 0 %d %d] '
                   '/Resources << /Font << /F1 %d 0 R >> >> /Contents %d 0 R%s >>'
                   % (pages, WIDTH, HEIGHT, font, content, annots))
    w.set(pages, '<< /Type /Pages /Kids [%s] /Count %d >>'
                 % (' '.join('%d 0 R' % kid for kid in kids), len(kids)))
    w.set(catalog, '<< /Type /Catalog /Pages %d 0 R '
                   '/AcroForm << /Fields [%d 0 R] /DR << /Font << /F1 %d 0 R >> >> '
                   '/DA (/F1 10 Tf 0 g) >> >>' % (pages, group, font))
    w.write(out('test-a11y.pdf'), catalog)


def make_many_pages_pdf():
    w = PDFWriter()
    catalog = w.reserve()
    pages = w.reserve()
    content = w.stream('', '')
    kids = []
    for _ in range(40):
        kids.append(w.add('<< /Type /Page /Parent %d 0 R /MediaBox [0 0 %d %d] '
                          '/Contents %d 0 R >>' % (pages, WIDTH, HEIGHT, content)))
    w.set(pages, '<< /Type /Pages /Kids [%s] /Count %d >>'
                 % (' '.join('%d 0 R' % kid for kid in kids), len(kids)))
    w.set(catalog, '<< /Type /Catalog /Pages %d 0 R >>' % pages)
    w.write(out('test-many-pages.pdf'), catalog)


def main():
    make_pdf()
    make_password_pdf()
    make_features_pdf()
    make_more_pdf()
    make_layers_pdf()
    make_transitions_pdf()
    make_bad_links_pdf()
    make_bad_xmp_pdf()
    make_outline_newlines_pdf()
    make_outline_nested_pdf()
    make_outline_expand_pdf()
    make_labels_outline_pdf()
    make_combo_pdf()
    make_dual_sizes_pdf()
    make_synctex_refs()
    make_a11y_pdf()
    make_many_pages_pdf()
    make_attachments_pdf()
    make_annots_pdf()
    make_images_pdf()
    make_fonts_pdf()
    make_transition_timing_pdf()
    make_rtl_pdf()
    make_ps()
    make_descend_no_pages_ps()
    make_tiff()
    make_cbz()
    make_djvu()
    make_dvi()
    make_dvi_color_specials()
    make_dvi_figure()
    make_dvi_fonts()
    make_not_an_archive_cbr()
    make_xps()
    make_links_djvu()
    make_no_page_info_djvu()
    make_aniso_tiff()
    make_bad_samples_tiff()
    make_huge_strip_tiff()
    make_comics()
    make_huge_size_cbz()
    make_links_xps()
    make_layout_xps()


if __name__ == '__main__':
    main()
