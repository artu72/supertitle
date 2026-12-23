# SPDX-License-Identifier: GPL-3.0-or-later
# Copyright (C) 2026 Andrea Mastellone
# Copr, source type SCM, SRPM build method "make_srpm": Copr runs (with network access)
#   make -f .copr/Makefile srpm outdir=DIR spec=rpm/supertitle.spec
# The sources (release tarball and the two engine submodules) are downloaded from the URLs
# in the spec; the binary build then runs without network.
spec ?= rpm/supertitle.spec
outdir ?= $(CURDIR)/build-srpm

srpm:
	command -v spectool >/dev/null || dnf -y install rpmdevtools
	command -v rpmbuild >/dev/null || dnf -y install rpm-build
	mkdir -p $(outdir)
	spectool -g -C $(outdir) $(spec)
	rpmbuild -bs --define "_sourcedir $(outdir)" --define "_srcrpmdir $(outdir)" $(spec)

.PHONY: srpm
