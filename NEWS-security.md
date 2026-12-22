Security fixes
==============

* Evince 49.alpha.4

    * Fix heap overflow loading PK fonts with large character codes
      in the DVI backend (#2178). (Germán Poo-Caamaño)
    * Quote the name of the document passed to nautilus-sendto by
      Send To (#2181). (Germán Poo-Caamaño; reported in Atril by
      Aditay Kumar)

* Evince 49.alpha.3

    * Do not trust the size of comics archive entries (#2176).
      CVE-2026-115544. (Germán Poo-Caamaño; reported by Ankur Tyagi
      of Cisco Talos)
    * Reject PK and GF fonts without characters in the DVI backend
      (#2177). (Germán Poo-Caamaño; reported by Benjamin Kincses)

* Evince 49.alpha.2

    * Fix use-after-free in the bundled SyncTeX parser (#2132).
      CVE-2026-63729. (Germán Poo-Caamaño; reported by Fatih Çelik)
    * Fix heap overflow decoding packed glyphs of PK fonts (#2169).
      CVE-2026-149759. (Germán Poo-Caamaño; reported by David Chen)
    * Escape field codes in the arguments passed to ev_spawn, which
      the fix for CVE-2026-46529 missed (#2153). CVE-2026-151237.
      (Germán Poo-Caamaño)
    * Fix out-of-bounds writes parsing TFM, GF, VF and PK fonts in
      the DVI backend. CVE-2026-151718. (Germán Poo-Caamaño)

* Evince 49.alpha.1

    * Quote strings in arguments used when calling ev_spawn (#2153).
      CVE-2026-46529. (Germán Poo-Caamaño; reported by Medeiros)

* Evince 3.24.1

    * Remove support for tar and tar-like commands in commics backend
      (#784630). CVE-2017-1000083. (Bastien Nocera)

* Evince 3.21.92

    * Fix a crash when processing button events in EvView (#769700)
      CVE-2013-3718. (Marek Kasik)

* Evince 2.91.5

    * Fix several security issues in dvi backend.
      CVE-2010-2640, CVE-2010-2641, CVE-2010-2642 and CVE-2010-2643.
      (José Aliste)

* Evince 0.7.0

    * Buffer overflow in PS backend (#380191).
      CVE-2006-5864. (Carlos Garcia Campos)
