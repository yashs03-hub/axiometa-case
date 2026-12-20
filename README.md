# axiometa-case

Parametric enclosure generator for Axiometa Genesis Mini module layouts.
See docs/superpowers/specs/ for the design.

`tools/` holds Arduino bring-up sketches for the AX22 modules the enclosure is
being designed around — pin discovery, display and encoder proof, and a
departure-board layout proof with placeholder data. Their headers record the
established pin mapping, which the vendor's own product-page example gets wrong
for this board.
