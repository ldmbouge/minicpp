# Sphinx configuration of the Python documentation of minicpp.
# Built by the CMake target python-docs (cmake --build build --target python-docs), which
# first generates the API reference pages (api/*.rst) from the compiled module
# (bindings/python/gendoc.py).
#
# The site looks best with the Furo theme and copy buttons on the code blocks
# (pip install -r docs/python/requirements.txt, in the Python that runs sphinx-build).
# Without them it falls back to Sphinx's built-in Alabaster theme.
import importlib.util


def installed(module):
    return importlib.util.find_spec(module) is not None


project = 'minicpp for Python'
author = 'the minicpp authors'
extensions = []
if installed('sphinx_copybutton'):
    extensions.append('sphinx_copybutton')
    copybutton_prompt_text = r'>>> |\.\.\. |\$ '
    copybutton_prompt_is_regexp = True
exclude_patterns = ['_build', 'examples']
html_title = 'minicpp for Python'
html_static_path = ['_static']
html_css_files = ['minicpp.css']
if installed('furo'):
    html_theme = 'furo'
    html_theme_options = {
        'navigation_with_keys': True,
        'top_of_page_buttons': [],
    }
else:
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
# Names without the module prefix (makeSolver, not minicpp.makeSolver), and long
# signatures with one parameter per line.
add_module_names = False
python_maximum_signature_line_length = 88
# The functions and classes of a page are listed in its table of contents (Furo's
# right-hand column), by their short name.
toc_object_entries_show_parents = 'hide'
# Signatures show types the way Python users write them; nitpicky would flag the
# collections.abc names (Sequence, Callable) that intersphinx is not configured to link.
nitpicky = False
