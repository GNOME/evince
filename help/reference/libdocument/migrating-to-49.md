Title: Migrating from Evince 48 to 49

Evince 49 uses GTK 4, and its libraries have a new API version, 4.0. This page describes how to port an application that uses libevdocument from Evince 48 to 49. The changes in the widgets and jobs are in the page of the same name in the reference of libevview.

## API version

The names of the libraries, the pkg-config modules and the introspection namespaces have the new version. The one of Evince 48 can be installed at the same time.

| Evince 48 | Evince 49 |
|---|---|
| `evince-document-3.0` | `evince-document-4.0` |
| `gi.require_version('EvinceDocument', '3.0')` | `gi.require_version('EvinceDocument', '4.0')` |

An application cannot use GTK 3 and GTK 4 in the same process, so port it to GTK 4 as well. GTK has [a guide](https://docs.gtk.org/gtk4/migrating-3to4.html) for that.

## Fonts

The list of fonts is a [iface@Gio.ListModel] of [class@Font], instead of a `GtkTreeModel` that the application had to create. The columns `EV_DOCUMENT_FONTS_COLUMN_NAME` and `EV_DOCUMENT_FONTS_COLUMN_DETAILS` are now the properties [property@Font:name] and [property@Font:details].

[method@DocumentFonts.scan] always scans the whole document. It has no number of pages nor return value, and `ev_document_fonts_get_progress()` was removed.

In Evince 48:

```c
GtkListStore *store;
GtkTreeIter iter;
gboolean valid;

ev_document_fonts_scan (fonts, ev_document_get_n_pages (document));

store = gtk_list_store_new (EV_DOCUMENT_FONTS_COLUMN_NUM_COLUMNS,
                            G_TYPE_STRING, G_TYPE_STRING);
ev_document_fonts_fill_model (fonts, GTK_TREE_MODEL (store));

valid = gtk_tree_model_get_iter_first (GTK_TREE_MODEL (store), &iter);
while (valid) {
        char *name;

        gtk_tree_model_get (GTK_TREE_MODEL (store), &iter,
                            EV_DOCUMENT_FONTS_COLUMN_NAME, &name,
                            -1);
        g_print ("%s\n", name);
        g_free (name);
        valid = gtk_tree_model_iter_next (GTK_TREE_MODEL (store), &iter);
}
g_object_unref (store);
```

In Evince 49:

```c
GListModel *model;

ev_document_fonts_scan (fonts);
model = ev_document_fonts_get_fonts (fonts);

for (guint i = 0; i < g_list_model_get_n_items (model); i++) {
        EvFont *font = g_list_model_get_item (model, i);

        g_print ("%s\n", ev_font_get_name (font));
        g_object_unref (font);
}
g_object_unref (model);
```

To show the fonts, use the model in a `GtkListView` or a `GtkColumnView`. The details are Pango markup, as before; the name is not.

A backend implements `get_fonts` instead of `fill_model`.

## Layers

[method@DocumentLayers.get_layers] returns a [iface@Gio.ListModel] of [class@LayerItem], instead of a `GtkTreeModel`. It is a tree: the items below another one are in [property@LayerItem:children].

| Evince 48 | Evince 49 |
|---|---|
| `EV_DOCUMENT_LAYERS_COLUMN_TITLE` | [property@LayerItem:title], which is not markup |
| `EV_DOCUMENT_LAYERS_COLUMN_LAYER` | [property@LayerItem:layer] |
| `EV_DOCUMENT_LAYERS_COLUMN_VISIBLE` | [method@DocumentLayers.layer_is_visible] |
| `EV_DOCUMENT_LAYERS_COLUMN_SHOWTOGGLE` | The item has a layer. Without one, it is only a title |
| `EV_DOCUMENT_LAYERS_COLUMN_RBGROUP` | [method@Layer.get_rb_group] |
| `EV_DOCUMENT_LAYERS_COLUMN_ENABLED` | Removed, it was always `TRUE` |

The list does not change when a layer is shown or hidden. Showing a layer hides the others in its radio button group, so ask the document again for the state of all of them.

In Evince 48:

```c
static void
print_layers (GtkTreeModel *model,
              GtkTreeIter  *parent)
{
        GtkTreeIter iter;
        gboolean valid;

        valid = gtk_tree_model_iter_children (model, &iter, parent);
        while (valid) {
                char *title;
                gboolean visible;

                gtk_tree_model_get (model, &iter,
                                    EV_DOCUMENT_LAYERS_COLUMN_TITLE, &title,
                                    EV_DOCUMENT_LAYERS_COLUMN_VISIBLE, &visible,
                                    -1);
                g_print ("%s: %d\n", title, visible);
                g_free (title);

                print_layers (model, &iter);
                valid = gtk_tree_model_iter_next (model, &iter);
        }
}
```

In Evince 49:

```c
static void
print_layers (EvDocumentLayers *layers,
              GListModel       *model)
{
        for (guint i = 0; i < g_list_model_get_n_items (model); i++) {
                EvLayerItem *item = g_list_model_get_item (model, i);
                EvLayer *layer = ev_layer_item_get_layer (item);
                GListModel *children = ev_layer_item_get_children (item);

                g_print ("%s: %d\n", ev_layer_item_get_title (item),
                         layer != NULL && ev_document_layers_layer_is_visible (layers, layer));
                if (children != NULL)
                        print_layers (layers, children);
                g_object_unref (item);
        }
}
```

To show the layers, use the model in a `GtkTreeListModel`, with a function that returns a new reference to the children of an item.

## Outline

[method@DocumentLinks.get_links_model] returns a [iface@Gio.ListModel] of [class@OutlineItem], instead of a `GtkTreeModel`. It is a tree, as the one of the layers.

| Evince 48 | Evince 49 |
|---|---|
| `EV_DOCUMENT_LINKS_COLUMN_MARKUP` | [property@OutlineItem:title], which is not markup |
| `EV_DOCUMENT_LINKS_COLUMN_LINK` | [property@OutlineItem:link] |
| `EV_DOCUMENT_LINKS_COLUMN_EXPAND` | [property@OutlineItem:expand] |
| `EV_DOCUMENT_LINKS_COLUMN_PAGE_LABEL` | [property@OutlineItem:page-label] |

As before, only `EvJobLinks` sets the page labels. Without it, use [method@DocumentLinks.get_link_page_label].

In Evince 48:

```c
static void
print_outline (GtkTreeModel *model,
               GtkTreeIter  *parent)
{
        GtkTreeIter iter;
        gboolean valid;

        valid = gtk_tree_model_iter_children (model, &iter, parent);
        while (valid) {
                char *markup;

                gtk_tree_model_get (model, &iter,
                                    EV_DOCUMENT_LINKS_COLUMN_MARKUP, &markup,
                                    -1);
                g_print ("%s\n", markup);
                g_free (markup);

                print_outline (model, &iter);
                valid = gtk_tree_model_iter_next (model, &iter);
        }
}
```

In Evince 49:

```c
static void
print_outline (GListModel *model)
{
        for (guint i = 0; i < g_list_model_get_n_items (model); i++) {
                EvOutlineItem *item = g_list_model_get_item (model, i);
                GListModel *children = ev_outline_item_get_children (item);

                g_print ("%s\n", ev_outline_item_get_title (item));
                if (children != NULL)
                        print_outline (children);
                g_object_unref (item);
        }
}
```

A backend creates the items with [ctor@OutlineItem.new], the ones below an item before it.

## Dates

The functions and fields that used `GTime` were removed. Use the ones with [struct@GLib.DateTime]:

| Evince 48 | Evince 49 |
|---|---|
| `ev_annotation_set_modified_from_time()` | [method@Annotation.set_modified_from_time_t] |
| `ev_attachment_get_modification_date()` | [method@Attachment.get_modification_datetime] |
| `ev_attachment_get_creation_date()` | [method@Attachment.get_creation_datetime] |
| `creation_date` in `EvDocumentInfo` | [method@DocumentInfo.get_created_datetime] |
| `modified_date` in `EvDocumentInfo` | [method@DocumentInfo.get_modified_datetime] |
| `EV_DOCUMENT_INFO_CREATION_DATE` | `EV_DOCUMENT_INFO_CREATION_DATETIME` |
| `EV_DOCUMENT_INFO_MOD_DATE` | `EV_DOCUMENT_INFO_MOD_DATETIME` |
| `ev_document_misc_format_date()` | `ev_document_misc_format_datetime()` |

[ctor@Attachment.new] takes the dates as [struct@GLib.DateTime] too.

## Colors

`GdkColor` does not exist in GTK 4. [iface@Selection] uses `GdkRGBA`, and so do the annotations:

| Evince 48 | Evince 49 |
|---|---|
| `ev_annotation_get_color()` | [method@Annotation.get_rgba] |
| `ev_annotation_set_color()` | [method@Annotation.set_rgba] |

## Search

There is one function to search, [method@DocumentFind.find_text], which works as `ev_document_find_find_text_extended()` did: it takes [flags@FindOptions] and returns a list of `EvFindRectangle`. `ev_document_find_find_text_with_options()` and the version with `case_sensitive` were removed.

| Evince 48 | Evince 49 |
|---|---|
| `ev_document_find_find_text (find, page, text, TRUE)` | `ev_document_find_find_text (find, page, text, EV_FIND_CASE_SENSITIVE)` |
| `ev_document_find_find_text (find, page, text, FALSE)` | `ev_document_find_find_text (find, page, text, EV_FIND_DEFAULT)` |

## Other changes

* [method@Attachment.open] takes a [class@Gio.AppLaunchContext] instead of a `GdkScreen` and a timestamp.
* `ev_document_factory_add_filters()` takes a `GtkFileDialog` instead of a `GtkFileChooser`, and replaces the filters it had.
* `ev_document_misc_get_screen_dpi()` was removed. Use `ev_document_misc_get_widget_dpi()`.
* The functions that draw thumbnails in a `GdkPixbuf` were removed. Use the ones with a cairo surface: `ev_document_misc_render_thumbnail_surface_with_frame()`, `ev_document_misc_render_loading_thumbnail_surface()` and `ev_document_misc_invert_surface()`.
* The `ev_backends_manager` functions, which were deprecated, were removed. Use the `ev_document_factory` ones.
* The types are declared with `G_DECLARE_FINAL_TYPE`, except [class@Document], [class@Attachment] and [class@Annotation] with its subclasses: an application cannot derive the others. Their `priv` fields and class structures are not public.

## Removed without a replacement

* `EvAsyncRenderer`.
* `ev_document_misc_get_page_border_size()` and `ev_document_misc_paint_one_page()`.
* The macros to register a backend, `EV_BACKEND_REGISTER()`, `EV_BACKEND_REGISTER_WITH_CODE()` and `EV_BACKEND_IMPLEMENT_INTERFACE()`. A backend is a module that exports `ev_backend_query_type()`, which returns its type.

`EvDocumentStructure` and `EvStructureElement`, which were added in Evince 48.6, are not in Evince 49.
