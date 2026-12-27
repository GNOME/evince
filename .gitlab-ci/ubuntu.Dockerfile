FROM ubuntu:26.04

ENV LANG=C.UTF-8 DEBIAN_FRONTEND=noninteractive

RUN apt-get -yqq update \
&& apt-get -yqq install --no-install-recommends \
    apt-utils \
&& apt-get -yqq install --no-install-recommends \
    libglib2.0-dev-bin gettext \
    yelp-tools itstool appstream \
    libgirepository1.0-dev \
    libexempi-dev \
    libarchive-dev \
    libsecret-1-dev libdbus-1-dev \
    libnautilus-extension-dev \
    libspectre-dev libtiff-dev libdjvulibre-dev \
    libkpathsea-dev libgxps-dev libsynctex-dev \
    libgtk-4-dev libgnome-desktop-4-dev libadwaita-1-dev \
    libsysprof-capture-4-dev gsettings-desktop-schemas-dev \
    poppler-data libpoppler-glib-dev \
    git ccache systemd ninja-build meson \
    desktop-file-utils gi-docgen \
    dbus mutter xvfb xauth libxtst-dev \
    texlive-binaries \
    libseccomp-dev bubblewrap \
&& apt-get clean \
&& useradd -u 1984 -ms /bin/sh user

USER user
WORKDIR /home/user
