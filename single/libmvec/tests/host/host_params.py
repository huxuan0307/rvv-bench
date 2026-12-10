"""SEW parameter selection shared by the host test suite.

The accuracy, rounding and paired host tests are written against a
width-parameterised model: a test names the binary32/binary64 family it
exercises and pulls that family's frozen fixtures from ``CSV_FIXTURES``.
``ENABLED_SEWS`` is the current parameter set passed to the suite.  Both
widths are enabled: binary64 owns the legacy/extra accuracy and paired
corpora, while binary32 owns the single-cell chain.  Tests that build their
own synthetic points do not need a fixture row and simply run.
"""
SUPPORTED_SEWS = (32, 64)
ENABLED_SEWS = (32, 64)

# One valid frozen accuracy CSV fixture per SEW.  The binary32 row is
# logf(2.0) = ln(2); the binary64 row is the historical sin fixture.
CSV_FIXTURES = {
    32: {'function': 'logf', 'x_bits': '40000000', 'y_bits': '3f317218'},
    64: {'function': 'sin', 'x_bits': '403a1ce76a5bc65c',
         'y_bits': '3fea942fd12cb9c5'},
}


def enabled(sew):
    """Return whether ``sew`` is in the current test parameter set."""
    return sew in ENABLED_SEWS
