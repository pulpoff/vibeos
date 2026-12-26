# Location's switch (org.gnome.system.location enabled) for test-awake, compiled here (the top directory's
# gschemas.compiled is the voice test's); libvibeos's tests' copy of the key
location_schemas = custom_target('location-schemas',
  input: '../../../libvibeos/tests/org.gnome.system.location.gschema.xml',
  output: 'gschemas.compiled',
  command: [find_program('glib-compile-schemas'), '--strict', '--targetdir=@OUTDIR@', '--schema-file=@INPUT@'])
