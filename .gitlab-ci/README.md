Evince CI infrastructure
------------------------

The build, test and pages jobs run in a custom Ubuntu image with the
libraries of all the backends, so that each job does not install them.
`ubuntu.Dockerfile` describes it. The jobs of the main branch use the
`gtk4` tag of the image; the ones of gnome-48 use `gtk3`.

Updating the image
------------------

Run the manual `update image` job from a pipeline of the main branch.
It builds `ubuntu.Dockerfile` and pushes it as
`registry.gitlab.gnome.org/gnome/evince/x86_64-ubuntu:gtk4`, and as
`gtk4-v<job id>`, to go back to it if needed.

To try a change locally before pushing it:

```
$ podman build -t evince-ci:gtk4 -f ubuntu.Dockerfile .
$ podman run --rm -it -v $PWD/..:/src:ro evince-ci:gtk4
```

To push it by hand instead of using the job:

```
$ podman login registry.gitlab.gnome.org
$ podman build -t registry.gitlab.gnome.org/gnome/evince/x86_64-ubuntu:gtk4 -f ubuntu.Dockerfile .
$ podman push registry.gitlab.gnome.org/gnome/evince/x86_64-ubuntu:gtk4
```
