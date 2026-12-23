"""Check that the installed package loads its library and can call it.

Needs no modem. Run it from outside the checkout, so that the installed
package is the one imported.
"""

from pathlib import Path

import rockblock960x as rb
from rockblock960x import _native

library = Path(_native._find_library())
print("Library:", library)
assert library.parent == Path(rb.__file__).resolve().parent, "not the packaged library"

assert rb.library_version() == rb.__version__
assert rb.MO_MAX == 340 and rb.MT_MAX == 270
assert rb.mo_status_text(rb.MoStatus.TRAFFIC_MANAGEMENT).startswith("Try later")

with rb.RockBlock960x():
    pass

print("rockblock960x", rb.__version__, "OK")
