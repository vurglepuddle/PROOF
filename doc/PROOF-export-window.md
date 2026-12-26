# Export sizes and background

Use **File > Export** to prepare one or more files. Each format row has its
own size. For a fresh drawing, **1x** gives one pixel per pixel in a pixel
document or one pixel per point in a point document.

For raster output, the window uses the first applicable size in this order.

1. A row size the user entered or saved.
2. A resolution stored on the single object or page being exported.
3. A resolution stored on the drawing.
4. **Default export resolution** in Preferences. Enter 0 to use **1x**.

Switching between objects without editing the rows picks up the new target’s
size. A stored resolution works without a stored filename. Opening a document
with a size hint and closing Export does not change the next drawing’s defaults.

The background starts with the drawing’s saved export colour, including its
opacity. Without a saved colour it starts transparent. A deliberate change
is written back with the other export options when a file is successfully
written. One Undo restores those options. It leaves exported files on disk.

The isolated widget controls in `test_export-window-show` are
`ExportWindowPictures.DefaultsAndDocumentHints` and
`ExportWindowPictures.BackgroundWriteAndUndo`. The latter checks a PNG
pixel, a cancelled export, a write failure and document Undo.
