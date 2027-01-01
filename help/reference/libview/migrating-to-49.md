Title: Migrating from Evince 48 to 49

Evince 49 uses GTK 4, and its libraries have a new API version, 4.0. This page describes how to port an application that uses libevview from Evince 48 to 49. Read first the page of the same name in the reference of libevdocument: it has the changes of the API version, and those of the documents.

| Evince 48 | Evince 49 |
|---|---|
| `evince-view-3.0` | `evince-view-4.0` |
| `gi.require_version('EvinceView', '3.0')` | `gi.require_version('EvinceView', '4.0')` |

## EvView

[class@View] derives from `GtkWidget`, not from `GtkContainer`, and [ctor@View.new] returns an `EvView`.

| Evince 48 | Evince 49 |
|---|---|
| `ev_view_get_has_selection()` | [method@View.has_selection] |
| `ev_view_find_changed()` | [method@View.find_started] |
| `ev_view_scroll()` | Emit the signal [signal@View::scroll] |
| `ev_view_set_loading()` | Removed, it was deprecated |

The view draws the shadow of the pages, the selection and the results of a search by itself. It does not need a style sheet, and the style classes `document-page`, `inverted` and `find-results` have no effect. The pages have no border: the one of [method@View.get_page_extents] is always 0.

The selection and the results have the accent color of the system if the application uses libadwaita 1.6 or later, and blue otherwise. libevview depends on libadwaita, but it does not call `adw_init()`.

## EvDocumentModel

| Evince 48 | Evince 49 |
|---|---|
| `ev_document_model_get_dual_page()` | [method@DocumentModel.get_page_layout] |
| `ev_document_model_set_dual_page()` | [method@DocumentModel.set_page_layout] |
| `EV_SIZING_BEST_FIT` | `EV_SIZING_FIT_PAGE` |

The property `fullscreen` and its functions were removed. Whether the window is in fullscreen belongs to the application.

## Jobs

The jobs that render a page or a thumbnail have a version for `GdkTexture` and another one for cairo surfaces. The ones for cairo surfaces are the jobs of Evince 48 with another name, and they are deprecated.

| Evince 48 | Evince 49 |
|---|---|
| `EvJobRender` | [class@JobRenderTexture], or `EvJobRenderCairo` |
| `EvJobThumbnail` | [class@JobThumbnailTexture], or `EvJobThumbnailCairo` |

The thumbnails have no frame nor output format: `ev_job_thumbnail_set_has_frame()` and `ev_job_thumbnail_set_output_format()` were removed. The colors of the selection are `GdkRGBA`.

[class@JobFonts] scans the whole document in a thread. It has no `updated` signal nor `scan_completed` field: when the job finishes, `ev_document_fonts_get_fonts()` returns all the fonts.

[method@JobLayers.get_model] returns the layers, a [iface@Gio.ListModel] of `EvLayerItem`. Use it instead of the field `model`.

[method@JobLinks.get_model] returns the outline, a [iface@Gio.ListModel] of `EvOutlineItem`, instead of a `GtkTreeModel`. The field `model` is private.

[ctor@JobFind.new] takes `EvFindOptions` instead of `case_sensitive`, and `ev_job_find_set_options()` was removed. Use [method@JobFind.get_n_main_results] instead of `ev_job_find_get_n_results()`.

## Icons

The `EV_STOCK_*` names and the `ev_stock_icons` functions were removed. Use the names of the icons.
