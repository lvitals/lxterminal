default_config_DATA = lxterminal.conf
default_configdir = $(datadir)/lxterminal

css_DATA = lxterminal.css
cssdir = $(datadir)/lxterminal

lxterminal.desktop_in_files = lxterminal.desktop.in
lxterminal.desktop.in_DATA = $(lxterminal.desktop_in_files:.desktop.in=.desktop)
lxterminal.desktop.indir = $(datadir)/applications

%.desktop: %.desktop.in
	sed 's/^_//' < $< > $@

lxterminal_images_DATA = lxterminal.png
lxterminal_imagesdir = $(datadir)/icons/hicolor/128x128/apps

EXTRA_DIST = \
	lxterminal.conf.in \
	$(css_DATA) \
	$(lxterminal_images_DATA) \
	$(lxterminal.desktop_in_files) \
	$(lxterminal.desktop.in_DATA) \
	$(default_config_DATA)
