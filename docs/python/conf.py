# Sphinx configuration of the Python documentation of minicpp.
# Built by the CMake target python-docs (cmake --build build --target python-docs), which
# first generates api.rst from the compiled module (bindings/python/gendoc.py).
project = 'minicpp for Python'
author = 'the minicpp authors'
extensions = []
exclude_patterns = ['_build', 'examples']
html_theme = 'alabaster'
html_theme_options = {
    'description': 'Constraint programming in Python',
    'fixed_sidebar': True,
    'page_width': '1100px',
    'sidebar_width': '230px',
}
html_sidebars = {'**': ['about.html', 'navigation.html', 'searchbox.html']}
highlight_language = 'python3'
default_role = 'py:obj'
primary_domain = 'py'
# Signatures show types the way Python users write them; nitpicky would flag the
# collections.abc names (Sequence, Callable) that intersphinx is not configured to link.
nitpicky = False
