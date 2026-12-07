/* =========================================================================
 * NewPy Runtime: Dynamic PDFium Wrapper (std/pdf)
 * Zero compile-time dependency: dynamically loads pdfium.dll at runtime
 * (just like std/scintilla and std/db).
 * Supports document metadata, bookmarks/TOC, page dimensions, UTF-8 text
 * extraction, text search, and high-DPI page rendering to RGBA or BMP.
 * ========================================================================= */

#define _CRT_SECURE_NO_WARNINGS
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

extern void* np_alloc(int64_t bytes);
typedef void (*NpGcFinalizer)(void* payload);
extern void* np_alloc_finalizable(int64_t bytes, NpGcFinalizer finalizer);
extern void np_gc_set_finalizer(void* payload, NpGcFinalizer finalizer);

static char* pdf_strdup_gc(const char* s) {
    if (!s) s = "";
    size_t n = strlen(s);
    char* out = (char*)np_alloc((int64_t)(n + 1));
    if (n > 0) memcpy(out, s, n);
    out[n] = '\0';
    return out;
}

#ifdef _WIN32
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#define PDF_CALL __stdcall
typedef HMODULE PdfLibHandle;
static PdfLibHandle pdf_dlopen(const char* name) { return LoadLibraryA(name); }
static void* pdf_dlsym(PdfLibHandle h, const char* sym) { return (void*)GetProcAddress(h, sym); }
#else
#include <dlfcn.h>
#define PDF_CALL
typedef void* PdfLibHandle;
static PdfLibHandle pdf_dlopen(const char* name) { return dlopen(name, RTLD_LAZY); }
static void* pdf_dlsym(PdfLibHandle h, const char* sym) { return dlsym(h, sym); }
#endif

/* Opaque PDFium handles */
typedef void* FPDF_DOCUMENT;
typedef void* FPDF_PAGE;
typedef void* FPDF_TEXTPAGE;
typedef void* FPDF_SCHHANDLE;
typedef void* FPDF_BITMAP;
typedef void* FPDF_BOOKMARK;
typedef void* FPDF_DEST;

/* PDFium bitmap formats & render flags */
#define FPDFBitmap_BGRA 4
#define FPDF_ANNOT 0x01
#define FPDF_LCD_TEXT 0x02

/* Function pointer types */
typedef void (PDF_CALL *FPDF_InitLibrary_fn)(void);
typedef void (PDF_CALL *FPDF_DestroyLibrary_fn)(void);
typedef FPDF_DOCUMENT (PDF_CALL *FPDF_LoadDocument_fn)(const char*, const char*);
typedef FPDF_DOCUMENT (PDF_CALL *FPDF_LoadMemDocument_fn)(const void*, int, const char*);
typedef void (PDF_CALL *FPDF_CloseDocument_fn)(FPDF_DOCUMENT);
typedef int (PDF_CALL *FPDF_GetPageCount_fn)(FPDF_DOCUMENT);
typedef unsigned long (PDF_CALL *FPDF_GetMetaText_fn)(FPDF_DOCUMENT, const char*, void*, unsigned long);
typedef FPDF_PAGE (PDF_CALL *FPDF_LoadPage_fn)(FPDF_DOCUMENT, int);
typedef void (PDF_CALL *FPDF_ClosePage_fn)(FPDF_PAGE);
typedef double (PDF_CALL *FPDF_GetPageWidth_fn)(FPDF_PAGE);
typedef double (PDF_CALL *FPDF_GetPageHeight_fn)(FPDF_PAGE);
typedef FPDF_TEXTPAGE (PDF_CALL *FPDFText_LoadPage_fn)(FPDF_PAGE);
typedef void (PDF_CALL *FPDFText_ClosePage_fn)(FPDF_TEXTPAGE);
typedef int (PDF_CALL *FPDFText_CountChars_fn)(FPDF_TEXTPAGE);
typedef int (PDF_CALL *FPDFText_GetText_fn)(FPDF_TEXTPAGE, int, int, unsigned short*);
typedef int (PDF_CALL *FPDFText_GetBoundedText_fn)(FPDF_TEXTPAGE, double, double, double, double, unsigned short*, int);
typedef FPDF_SCHHANDLE (PDF_CALL *FPDFText_FindStart_fn)(FPDF_TEXTPAGE, const unsigned short*, unsigned long, int);
typedef int (PDF_CALL *FPDFText_FindNext_fn)(FPDF_SCHHANDLE);
typedef int (PDF_CALL *FPDFText_GetSchResultIndex_fn)(FPDF_SCHHANDLE);
typedef int (PDF_CALL *FPDFText_GetSchCount_fn)(FPDF_SCHHANDLE);
typedef void (PDF_CALL *FPDFText_FindClose_fn)(FPDF_SCHHANDLE);
typedef int (PDF_CALL *FPDFText_CountRects_fn)(FPDF_TEXTPAGE, int, int);
typedef int (PDF_CALL *FPDFText_GetRect_fn)(FPDF_TEXTPAGE, int, double*, double*, double*, double*);
typedef FPDF_BITMAP (PDF_CALL *FPDFBitmap_CreateEx_fn)(int, int, int, void*, int);
typedef void (PDF_CALL *FPDFBitmap_FillRect_fn)(FPDF_BITMAP, int, int, int, int, unsigned long);
typedef void (PDF_CALL *FPDF_RenderPageBitmap_fn)(FPDF_BITMAP, FPDF_PAGE, int, int, int, int, int, int);
typedef void (PDF_CALL *FPDFBitmap_Destroy_fn)(FPDF_BITMAP);
typedef FPDF_BOOKMARK (PDF_CALL *FPDFBookmark_GetFirstChild_fn)(FPDF_DOCUMENT, FPDF_BOOKMARK);
typedef FPDF_BOOKMARK (PDF_CALL *FPDFBookmark_GetNextSibling_fn)(FPDF_DOCUMENT, FPDF_BOOKMARK);
typedef unsigned long (PDF_CALL *FPDFBookmark_GetTitle_fn)(FPDF_BOOKMARK, void*, unsigned long);
typedef FPDF_DEST (PDF_CALL *FPDFBookmark_GetDest_fn)(FPDF_DOCUMENT, FPDF_BOOKMARK);
typedef int (PDF_CALL *FPDFDest_GetDestPageIndex_fn)(FPDF_DOCUMENT, FPDF_DEST);

static struct {
    int tried;
    int ok;
    PdfLibHandle lib;
    FPDF_InitLibrary_fn init_lib;
    FPDF_DestroyLibrary_fn destroy_lib;
    FPDF_LoadDocument_fn load_doc;
    FPDF_LoadMemDocument_fn load_mem_doc;
    FPDF_CloseDocument_fn close_doc;
    FPDF_GetPageCount_fn get_page_count;
    FPDF_GetMetaText_fn get_meta_text;
    FPDF_LoadPage_fn load_page;
    FPDF_ClosePage_fn close_page;
    FPDF_GetPageWidth_fn get_page_width;
    FPDF_GetPageHeight_fn get_page_height;
    FPDFText_LoadPage_fn text_load;
    FPDFText_ClosePage_fn text_close;
    FPDFText_CountChars_fn text_count;
    FPDFText_GetText_fn text_get;
    FPDFText_GetBoundedText_fn text_bounded;
    FPDFText_FindStart_fn find_start;
    FPDFText_FindNext_fn find_next;
    FPDFText_GetSchResultIndex_fn find_index;
    FPDFText_GetSchCount_fn find_count;
    FPDFText_FindClose_fn find_close;
    FPDFText_CountRects_fn count_rects;
    FPDFText_GetRect_fn get_rect;
    FPDFBitmap_CreateEx_fn bmp_create_ex;
    FPDFBitmap_FillRect_fn bmp_fill_rect;
    FPDF_RenderPageBitmap_fn render_bmp;
    FPDFBitmap_Destroy_fn bmp_destroy;
    FPDFBookmark_GetFirstChild_fn bm_first;
    FPDFBookmark_GetNextSibling_fn bm_next;
    FPDFBookmark_GetTitle_fn bm_title;
    FPDFBookmark_GetDest_fn bm_dest;
    FPDFDest_GetDestPageIndex_fn dest_page;
} g_pdf = {0};

static int pdf_bind_symbols(PdfLibHandle lib) {
    if (!lib) return 0;
    g_pdf.init_lib = (FPDF_InitLibrary_fn)pdf_dlsym(lib, "FPDF_InitLibrary");
    g_pdf.destroy_lib = (FPDF_DestroyLibrary_fn)pdf_dlsym(lib, "FPDF_DestroyLibrary");
    g_pdf.load_doc = (FPDF_LoadDocument_fn)pdf_dlsym(lib, "FPDF_LoadDocument");
    g_pdf.load_mem_doc = (FPDF_LoadMemDocument_fn)pdf_dlsym(lib, "FPDF_LoadMemDocument");
    g_pdf.close_doc = (FPDF_CloseDocument_fn)pdf_dlsym(lib, "FPDF_CloseDocument");
    g_pdf.get_page_count = (FPDF_GetPageCount_fn)pdf_dlsym(lib, "FPDF_GetPageCount");
    g_pdf.get_meta_text = (FPDF_GetMetaText_fn)pdf_dlsym(lib, "FPDF_GetMetaText");
    g_pdf.load_page = (FPDF_LoadPage_fn)pdf_dlsym(lib, "FPDF_LoadPage");
    g_pdf.close_page = (FPDF_ClosePage_fn)pdf_dlsym(lib, "FPDF_ClosePage");
    g_pdf.get_page_width = (FPDF_GetPageWidth_fn)pdf_dlsym(lib, "FPDF_GetPageWidth");
    g_pdf.get_page_height = (FPDF_GetPageHeight_fn)pdf_dlsym(lib, "FPDF_GetPageHeight");
    g_pdf.text_load = (FPDFText_LoadPage_fn)pdf_dlsym(lib, "FPDFText_LoadPage");
    g_pdf.text_close = (FPDFText_ClosePage_fn)pdf_dlsym(lib, "FPDFText_ClosePage");
    g_pdf.text_count = (FPDFText_CountChars_fn)pdf_dlsym(lib, "FPDFText_CountChars");
    g_pdf.text_get = (FPDFText_GetText_fn)pdf_dlsym(lib, "FPDFText_GetText");
    g_pdf.text_bounded = (FPDFText_GetBoundedText_fn)pdf_dlsym(lib, "FPDFText_GetBoundedText");
    g_pdf.find_start = (FPDFText_FindStart_fn)pdf_dlsym(lib, "FPDFText_FindStart");
    g_pdf.find_next = (FPDFText_FindNext_fn)pdf_dlsym(lib, "FPDFText_FindNext");
    g_pdf.find_index = (FPDFText_GetSchResultIndex_fn)pdf_dlsym(lib, "FPDFText_GetSchResultIndex");
    g_pdf.find_count = (FPDFText_GetSchCount_fn)pdf_dlsym(lib, "FPDFText_GetSchCount");
    g_pdf.find_close = (FPDFText_FindClose_fn)pdf_dlsym(lib, "FPDFText_FindClose");
    g_pdf.count_rects = (FPDFText_CountRects_fn)pdf_dlsym(lib, "FPDFText_CountRects");
    g_pdf.get_rect = (FPDFText_GetRect_fn)pdf_dlsym(lib, "FPDFText_GetRect");
    g_pdf.bmp_create_ex = (FPDFBitmap_CreateEx_fn)pdf_dlsym(lib, "FPDFBitmap_CreateEx");
    g_pdf.bmp_fill_rect = (FPDFBitmap_FillRect_fn)pdf_dlsym(lib, "FPDFBitmap_FillRect");
    g_pdf.render_bmp = (FPDF_RenderPageBitmap_fn)pdf_dlsym(lib, "FPDF_RenderPageBitmap");
    g_pdf.bmp_destroy = (FPDFBitmap_Destroy_fn)pdf_dlsym(lib, "FPDFBitmap_Destroy");
    g_pdf.bm_first = (FPDFBookmark_GetFirstChild_fn)pdf_dlsym(lib, "FPDFBookmark_GetFirstChild");
    g_pdf.bm_next = (FPDFBookmark_GetNextSibling_fn)pdf_dlsym(lib, "FPDFBookmark_GetNextSibling");
    g_pdf.bm_title = (FPDFBookmark_GetTitle_fn)pdf_dlsym(lib, "FPDFBookmark_GetTitle");
    g_pdf.bm_dest = (FPDFBookmark_GetDest_fn)pdf_dlsym(lib, "FPDFBookmark_GetDest");
    g_pdf.dest_page = (FPDFDest_GetDestPageIndex_fn)pdf_dlsym(lib, "FPDFDest_GetDestPageIndex");

    if (!g_pdf.init_lib || !g_pdf.load_doc || !g_pdf.close_doc || !g_pdf.get_page_count ||
        !g_pdf.load_page || !g_pdf.close_page || !g_pdf.bmp_create_ex || !g_pdf.render_bmp || !g_pdf.bmp_destroy) {
        return 0;
    }
    g_pdf.lib = lib;
    g_pdf.init_lib();
    g_pdf.ok = 1;
    return 1;
}

static int pdf_ensure_init(void) {
    if (g_pdf.ok) return 1;
    if (g_pdf.tried) return 0;
    g_pdf.tried = 1;
#ifdef _WIN32
    static const char* names[] = { "pdfium.dll", "pdfium_x64.dll", NULL };
#elif defined(__APPLE__)
    static const char* names[] = { "libpdfium.dylib", NULL };
#else
    static const char* names[] = { "libpdfium.so", "libpdfium.so.1", NULL };
#endif
    for (int i = 0; names[i]; ++i) {
        PdfLibHandle h = pdf_dlopen(names[i]);
        if (h && pdf_bind_symbols(h)) return 1;
    }
    return 0;
}

/* UTF-16LE -> UTF-8 helper (GC allocated) */
static char* pdf_u16_to_u8_gc(const unsigned short* u16, int count) {
    if (!u16 || count <= 0) return pdf_strdup_gc("");
    size_t cap = (size_t)count * 3 + 4;
    char* tmp = (char*)malloc(cap);
    size_t j = 0;
    for (int i = 0; i < count; ++i) {
        unsigned int ch = u16[i];
        if (ch == 0) break;
        if (ch >= 0xD800 && ch <= 0xDBFF && i + 1 < count) {
            unsigned int lo = u16[i + 1];
            if (lo >= 0xDC00 && lo <= 0xDFFF) {
                ch = 0x10000 + (((ch - 0xD800) << 10) | (lo - 0xDC00));
                i++;
            }
        }
        if (ch < 0x80) {
            tmp[j++] = (char)ch;
        } else if (ch < 0x800) {
            tmp[j++] = (char)(0xC0 | (ch >> 6));
            tmp[j++] = (char)(0x80 | (ch & 0x3F));
        } else if (ch < 0x10000) {
            tmp[j++] = (char)(0xE0 | (ch >> 12));
            tmp[j++] = (char)(0x80 | ((ch >> 6) & 0x3F));
            tmp[j++] = (char)(0x80 | (ch & 0x3F));
        } else {
            tmp[j++] = (char)(0xF0 | (ch >> 18));
            tmp[j++] = (char)(0x80 | ((ch >> 12) & 0x3F));
            tmp[j++] = (char)(0x80 | ((ch >> 6) & 0x3F));
            tmp[j++] = (char)(0x80 | (ch & 0x3F));
        }
    }
    tmp[j] = '\0';
    char* res = pdf_strdup_gc(tmp);
    free(tmp);
    return res;
}

/* UTF-8 -> UTF-16LE helper (malloc'd, NUL-terminated) */
static unsigned short* pdf_u8_to_u16(const char* s) {
    if (!s) s = "";
    size_t len = strlen(s);
    unsigned short* out = (unsigned short*)calloc(len + 2, sizeof(unsigned short));
    size_t j = 0;
    for (size_t i = 0; i < len; ) {
        unsigned char c = (unsigned char)s[i];
        unsigned int cp = 0;
        if (c < 0x80) { cp = c; i += 1; }
        else if ((c & 0xE0) == 0xC0 && i + 1 < len) {
            cp = ((unsigned int)(c & 0x1F) << 6) | (unsigned int)(s[i + 1] & 0x3F);
            i += 2;
        } else if ((c & 0xF0) == 0xE0 && i + 2 < len) {
            cp = ((unsigned int)(c & 0x0F) << 12) | ((unsigned int)(s[i + 1] & 0x3F) << 6) | (unsigned int)(s[i + 2] & 0x3F);
            i += 3;
        } else {
            cp = '?'; i += 1;
        }
        out[j++] = (unsigned short)(cp & 0xFFFF);
    }
    out[j] = 0;
    return out;
}

typedef struct NpPdfDoc {
    FPDF_DOCUMENT doc;
    void* owned_mem; /* for open_bytes */
} NpPdfDoc;

typedef struct NpPdfPage {
    FPDF_PAGE page;
    NpPdfDoc* owner;
} NpPdfPage;

int64_t np_pdf_is_null(void* p) {
    return p == NULL ? 1 : 0;
}

int64_t np_pdf_is_available(void) {
    return pdf_ensure_init() ? 1 : 0;
}

int64_t np_pdf_load_library(const char* path) {
    if (g_pdf.ok) return 1;
    if (!path || !*path) return pdf_ensure_init() ? 1 : 0;
    PdfLibHandle h = pdf_dlopen(path);
    return (h && pdf_bind_symbols(h)) ? 1 : 0;
}

void np_pdf_close(void* dh);

void* np_pdf_open(const char* path, const char* password) {
    if (!pdf_ensure_init() || !path) return NULL;
    const char* pw = (password && password[0]) ? password : NULL;
    FPDF_DOCUMENT d = g_pdf.load_doc(path, pw);
    if (!d) return NULL;
    NpPdfDoc* wrap = (NpPdfDoc*)np_alloc_finalizable((int64_t)sizeof(NpPdfDoc), np_pdf_close);
    wrap->doc = d;
    return wrap;
}

void* np_pdf_open_bytes(const void* data, int64_t len, const char* password) {
    if (!pdf_ensure_init() || !g_pdf.load_mem_doc || !data || len <= 0) return NULL;
    void* copy = malloc((size_t)len);
    if (!copy) return NULL;
    memcpy(copy, data, (size_t)len);
    const char* pw = (password && password[0]) ? password : NULL;
    FPDF_DOCUMENT d = g_pdf.load_mem_doc(copy, (int)len, pw);
    if (!d) { free(copy); return NULL; }
    NpPdfDoc* wrap = (NpPdfDoc*)np_alloc_finalizable((int64_t)sizeof(NpPdfDoc), np_pdf_close);
    wrap->doc = d;
    wrap->owned_mem = copy;
    return wrap;
}

void np_pdf_close(void* dh) {
    if (!dh) return;
    NpPdfDoc* wrap = (NpPdfDoc*)dh;
    np_gc_set_finalizer(wrap, NULL);
    if (wrap->doc && g_pdf.close_doc) {
        g_pdf.close_doc(wrap->doc);
        wrap->doc = NULL;
    }
    if (wrap->owned_mem) {
        free(wrap->owned_mem);
        wrap->owned_mem = NULL;
    }
}

int64_t np_pdf_page_count(void* dh) {
    if (!dh || !g_pdf.ok) return 0;
    NpPdfDoc* wrap = (NpPdfDoc*)dh;
    return wrap->doc ? (int64_t)g_pdf.get_page_count(wrap->doc) : 0;
}

const char* np_pdf_meta(void* dh, const char* tag) {
    if (!dh || !tag || !g_pdf.ok || !g_pdf.get_meta_text) return pdf_strdup_gc("");
    NpPdfDoc* wrap = (NpPdfDoc*)dh;
    if (!wrap->doc) return pdf_strdup_gc("");
    unsigned long bytes = g_pdf.get_meta_text(wrap->doc, tag, NULL, 0);
    if (bytes <= 2) return pdf_strdup_gc("");
    unsigned short* buf = (unsigned short*)calloc(bytes / 2 + 2, sizeof(unsigned short));
    g_pdf.get_meta_text(wrap->doc, tag, buf, bytes);
    char* res = pdf_u16_to_u8_gc(buf, (int)(bytes / 2));
    free(buf);
    return res;
}

/* Flatten bookmarks into a newline-delimited string: "depth\tpage\ttitle\n..." */
static void pdf_walk_bookmarks(FPDF_DOCUMENT doc, FPDF_BOOKMARK bm, int depth, char** out, size_t* len, size_t* cap) {
    while (bm) {
        unsigned long tbytes = g_pdf.bm_title ? g_pdf.bm_title(bm, NULL, 0) : 0;
        char* title = pdf_strdup_gc("");
        if (tbytes > 2) {
            unsigned short* tbuf = (unsigned short*)calloc(tbytes / 2 + 2, sizeof(unsigned short));
            g_pdf.bm_title(bm, tbuf, tbytes);
            title = pdf_u16_to_u8_gc(tbuf, (int)(tbytes / 2));
            free(tbuf);
        }
        int page_idx = -1;
        if (g_pdf.bm_dest && g_pdf.dest_page) {
            FPDF_DEST dest = g_pdf.bm_dest(doc, bm);
            if (dest) page_idx = g_pdf.dest_page(doc, dest);
        }
        size_t tlen = strlen(title);
        size_t need = *len + tlen + 48;
        if (need > *cap) {
            *cap = need * 2;
            *out = (char*)realloc(*out, *cap);
        }
        int written = snprintf(*out + *len, *cap - *len, "%d\t%d\t%s\n", depth, page_idx, title);
        if (written > 0) *len += (size_t)written;

        if (g_pdf.bm_first && depth < 16) {
            FPDF_BOOKMARK child = g_pdf.bm_first(doc, bm);
            if (child) pdf_walk_bookmarks(doc, child, depth + 1, out, len, cap);
        }
        bm = g_pdf.bm_next ? g_pdf.bm_next(doc, bm) : NULL;
    }
}

const char* np_pdf_bookmarks_tsv(void* dh) {
    if (!dh || !g_pdf.ok || !g_pdf.bm_first) return pdf_strdup_gc("");
    NpPdfDoc* wrap = (NpPdfDoc*)dh;
    if (!wrap->doc) return pdf_strdup_gc("");
    FPDF_BOOKMARK first = g_pdf.bm_first(wrap->doc, NULL);
    if (!first) return pdf_strdup_gc("");
    size_t cap = 256, len = 0;
    char* buf = (char*)malloc(cap);
    buf[0] = '\0';
    pdf_walk_bookmarks(wrap->doc, first, 0, &buf, &len, &cap);
    char* res = pdf_strdup_gc(buf);
    free(buf);
    return res;
}

void np_pdf_close_page(void* ph);

void* np_pdf_load_page(void* dh, int64_t index) {
    if (!dh || !g_pdf.ok) return NULL;
    NpPdfDoc* wrap = (NpPdfDoc*)dh;
    if (!wrap->doc) return NULL;
    FPDF_PAGE p = g_pdf.load_page(wrap->doc, (int)index);
    if (!p) return NULL;
    NpPdfPage* pw = (NpPdfPage*)np_alloc_finalizable((int64_t)sizeof(NpPdfPage), np_pdf_close_page);
    pw->page = p;
    pw->owner = wrap;
    return pw;
}

void np_pdf_close_page(void* ph) {
    if (!ph) return;
    NpPdfPage* pw = (NpPdfPage*)ph;
    np_gc_set_finalizer(pw, NULL);
    if (pw->page && g_pdf.close_page) {
        g_pdf.close_page(pw->page);
        pw->page = NULL;
    }
    pw->owner = NULL;
}

double np_pdf_page_width(void* ph) {
    if (!ph || !g_pdf.ok || !g_pdf.get_page_width) return 0.0;
    NpPdfPage* pw = (NpPdfPage*)ph;
    return pw->page ? g_pdf.get_page_width(pw->page) : 0.0;
}

double np_pdf_page_height(void* ph) {
    if (!ph || !g_pdf.ok || !g_pdf.get_page_height) return 0.0;
    NpPdfPage* pw = (NpPdfPage*)ph;
    return pw->page ? g_pdf.get_page_height(pw->page) : 0.0;
}

int64_t np_pdf_page_char_count(void* ph) {
    if (!ph || !g_pdf.ok || !g_pdf.text_load || !g_pdf.text_count || !g_pdf.text_close) return 0;
    NpPdfPage* pw = (NpPdfPage*)ph;
    if (!pw->page) return 0;
    FPDF_TEXTPAGE tp = g_pdf.text_load(pw->page);
    if (!tp) return 0;
    int cnt = g_pdf.text_count(tp);
    g_pdf.text_close(tp);
    return cnt > 0 ? (int64_t)cnt : 0;
}

const char* np_pdf_page_text(void* ph) {
    if (!ph || !g_pdf.ok || !g_pdf.text_load || !g_pdf.text_count || !g_pdf.text_get || !g_pdf.text_close) {
        return pdf_strdup_gc("");
    }
    NpPdfPage* pw = (NpPdfPage*)ph;
    if (!pw->page) return pdf_strdup_gc("");
    FPDF_TEXTPAGE tp = g_pdf.text_load(pw->page);
    if (!tp) return pdf_strdup_gc("");
    int cnt = g_pdf.text_count(tp);
    if (cnt <= 0) { g_pdf.text_close(tp); return pdf_strdup_gc(""); }
    unsigned short* u16 = (unsigned short*)calloc((size_t)cnt + 2, sizeof(unsigned short));
    int got = g_pdf.text_get(tp, 0, cnt, u16);
    g_pdf.text_close(tp);
    char* res = pdf_u16_to_u8_gc(u16, got > 0 ? got : cnt);
    free(u16);
    return res;
}

const char* np_pdf_page_search_csv(void* ph, const char* query, int64_t match_case) {
    if (!ph || !query || !*query || !g_pdf.ok || !g_pdf.text_load || !g_pdf.find_start ||
        !g_pdf.find_next || !g_pdf.find_index || !g_pdf.find_close || !g_pdf.text_close) {
        return pdf_strdup_gc("");
    }
    NpPdfPage* pw = (NpPdfPage*)ph;
    if (!pw->page) return pdf_strdup_gc("");
    FPDF_TEXTPAGE tp = g_pdf.text_load(pw->page);
    if (!tp) return pdf_strdup_gc("");
    unsigned short* q16 = pdf_u8_to_u16(query);
    unsigned long flags = match_case ? 0x00000001UL : 0UL;
    FPDF_SCHHANDLE sh = g_pdf.find_start(tp, q16, flags, 0);
    free(q16);
    if (!sh) { g_pdf.text_close(tp); return pdf_strdup_gc(""); }

    size_t cap = 128, len = 0;
    char* buf = (char*)malloc(cap);
    buf[0] = '\0';
    int first = 1;
    while (g_pdf.find_next(sh)) {
        int idx = g_pdf.find_index(sh);
        if (len + 24 > cap) { cap *= 2; buf = (char*)realloc(buf, cap); }
        len += (size_t)snprintf(buf + len, cap - len, "%s%d", first ? "" : ",", idx);
        first = 0;
    }
    g_pdf.find_close(sh);
    g_pdf.text_close(tp);
    char* res = pdf_strdup_gc(buf);
    free(buf);
    return res;
}

const char* np_pdf_page_text_range(void* ph, int64_t start, int64_t count) {
    if (!ph || count <= 0 || !g_pdf.ok || !g_pdf.text_load || !g_pdf.text_count ||
        !g_pdf.text_get || !g_pdf.text_close) {
        return pdf_strdup_gc("");
    }
    NpPdfPage* pw = (NpPdfPage*)ph;
    if (!pw->page) return pdf_strdup_gc("");
    FPDF_TEXTPAGE tp = g_pdf.text_load(pw->page);
    if (!tp) return pdf_strdup_gc("");
    int total = g_pdf.text_count(tp);
    if (total <= 0) { g_pdf.text_close(tp); return pdf_strdup_gc(""); }
    int s = (int)(start < 0 ? 0 : start);
    if (s >= total) { g_pdf.text_close(tp); return pdf_strdup_gc(""); }
    int c = (int)count;
    if (s + c > total) c = total - s;
    unsigned short* u16 = (unsigned short*)calloc((size_t)c + 2, sizeof(unsigned short));
    int got = g_pdf.text_get(tp, s, c, u16);
    g_pdf.text_close(tp);
    char* res = pdf_u16_to_u8_gc(u16, got > 0 ? got : c);
    free(u16);
    return res;
}

const char* np_pdf_page_text_in_rect(void* ph, double left, double top, double right, double bottom) {
    if (!ph || !g_pdf.ok || !g_pdf.text_load || !g_pdf.text_bounded || !g_pdf.text_close) {
        return pdf_strdup_gc("");
    }
    NpPdfPage* pw = (NpPdfPage*)ph;
    if (!pw->page) return pdf_strdup_gc("");
    FPDF_TEXTPAGE tp = g_pdf.text_load(pw->page);
    if (!tp) return pdf_strdup_gc("");
    int need = g_pdf.text_bounded(tp, left, top, right, bottom, NULL, 0);
    if (need <= 0) { g_pdf.text_close(tp); return pdf_strdup_gc(""); }
    unsigned short* u16 = (unsigned short*)calloc((size_t)need + 2, sizeof(unsigned short));
    int got = g_pdf.text_bounded(tp, left, top, right, bottom, u16, need + 1);
    g_pdf.text_close(tp);
    char* res = pdf_u16_to_u8_gc(u16, got > 0 ? got : need);
    free(u16);
    return res;
}

/* Returns TSV lines: "char_index\tchar_count\tleft\ttop\tright\tbottom\n" (one line per rect) */
const char* np_pdf_page_search_rects_tsv(void* ph, const char* query, int64_t match_case, int64_t whole_word) {
    if (!ph || !query || !*query || !g_pdf.ok || !g_pdf.text_load || !g_pdf.find_start ||
        !g_pdf.find_next || !g_pdf.find_index || !g_pdf.find_close || !g_pdf.text_close) {
        return pdf_strdup_gc("");
    }
    NpPdfPage* pw = (NpPdfPage*)ph;
    if (!pw->page) return pdf_strdup_gc("");
    FPDF_TEXTPAGE tp = g_pdf.text_load(pw->page);
    if (!tp) return pdf_strdup_gc("");
    unsigned short* q16 = pdf_u8_to_u16(query);
    unsigned long flags = 0UL;
    if (match_case) flags |= 0x00000001UL;
    if (whole_word) flags |= 0x00000002UL;
    FPDF_SCHHANDLE sh = g_pdf.find_start(tp, q16, flags, 0);
    free(q16);
    if (!sh) { g_pdf.text_close(tp); return pdf_strdup_gc(""); }

    size_t cap = 256, len = 0;
    char* buf = (char*)malloc(cap);
    buf[0] = '\0';
    int fallback_len = (int)strlen(query);
    while (g_pdf.find_next(sh)) {
        int idx = g_pdf.find_index(sh);
        int cnt = g_pdf.find_count ? g_pdf.find_count(sh) : fallback_len;
        if (cnt <= 0) cnt = fallback_len;
        int rcnt = (g_pdf.count_rects && g_pdf.get_rect) ? g_pdf.count_rects(tp, idx, cnt) : 0;
        if (rcnt <= 0) {
            if (len + 64 > cap) { cap *= 2; buf = (char*)realloc(buf, cap); }
            len += (size_t)snprintf(buf + len, cap - len, "%d\t%d\t0\t0\t0\t0\n", idx, cnt);
        } else {
            for (int r = 0; r < rcnt; ++r) {
                double l = 0, t = 0, ri = 0, b = 0;
                if (g_pdf.get_rect(tp, r, &l, &t, &ri, &b)) {
                    if (len + 96 > cap) { cap *= 2; buf = (char*)realloc(buf, cap); }
                    len += (size_t)snprintf(buf + len, cap - len, "%d\t%d\t%.2f\t%.2f\t%.2f\t%.2f\n", idx, cnt, l, t, ri, b);
                }
            }
        }
    }
    g_pdf.find_close(sh);
    g_pdf.text_close(tp);
    char* res = pdf_strdup_gc(buf);
    free(buf);
    return res;
}

int64_t np_pdf_page_render_rgba(void* ph, int64_t width, int64_t height,
                                int64_t bg_r, int64_t bg_g, int64_t bg_b, void* dst_rgba) {
    if (!ph || !dst_rgba || width <= 0 || height <= 0 || !g_pdf.ok) return 0;
    NpPdfPage* pw = (NpPdfPage*)ph;
    if (!pw->page) return 0;
    int w = (int)width;
    int h = (int)height;
    int stride = w * 4;
    unsigned char* bgra = (unsigned char*)malloc((size_t)stride * (size_t)h);
    if (!bgra) return 0;
    FPDF_BITMAP bmp = g_pdf.bmp_create_ex(w, h, FPDFBitmap_BGRA, bgra, stride);
    if (!bmp) { free(bgra); return 0; }
    unsigned long bg_col = 0xFF000000UL | (((unsigned long)(bg_r & 0xFF)) << 16) |
                           (((unsigned long)(bg_g & 0xFF)) << 8) | ((unsigned long)(bg_b & 0xFF));
    if (g_pdf.bmp_fill_rect) g_pdf.bmp_fill_rect(bmp, 0, 0, w, h, bg_col);
    g_pdf.render_bmp(bmp, pw->page, 0, 0, w, h, 0, FPDF_ANNOT | FPDF_LCD_TEXT);
    g_pdf.bmp_destroy(bmp);

    /* Convert BGRA -> RGBA */
    unsigned char* out = (unsigned char*)dst_rgba;
    size_t px_count = (size_t)w * (size_t)h;
    for (size_t i = 0; i < px_count; ++i) {
        out[i * 4 + 0] = bgra[i * 4 + 2];
        out[i * 4 + 1] = bgra[i * 4 + 1];
        out[i * 4 + 2] = bgra[i * 4 + 0];
        out[i * 4 + 3] = bgra[i * 4 + 3];
    }
    free(bgra);
    return 1;
}

int64_t np_pdf_page_render_bmp(void* ph, const char* path, int64_t dpi) {
    if (!ph || !path || !g_pdf.ok) return 0;
    if (dpi <= 0) dpi = 150;
    double pw = np_pdf_page_width(ph);
    double ph_pt = np_pdf_page_height(ph);
    if (pw <= 0.0 || ph_pt <= 0.0) return 0;
    int w = (int)(pw * (double)dpi / 72.0 + 0.5);
    int h = (int)(ph_pt * (double)dpi / 72.0 + 0.5);
    if (w < 1) w = 1;
    if (h < 1) h = 1;

    unsigned char* rgba = (unsigned char*)malloc((size_t)w * (size_t)h * 4);
    if (!rgba) return 0;
    if (!np_pdf_page_render_rgba(ph, w, h, 255, 255, 255, rgba)) {
        free(rgba);
        return 0;
    }

    int row_stride = (w * 3 + 3) & ~3;
    uint32_t img_size = (uint32_t)(row_stride * h);
    uint32_t file_size = 54 + img_size;
    unsigned char hdr[54];
    memset(hdr, 0, sizeof(hdr));
    hdr[0] = 'B'; hdr[1] = 'M';
    hdr[2] = (unsigned char)(file_size & 0xFF);
    hdr[3] = (unsigned char)((file_size >> 8) & 0xFF);
    hdr[4] = (unsigned char)((file_size >> 16) & 0xFF);
    hdr[5] = (unsigned char)((file_size >> 24) & 0xFF);
    hdr[10] = 54;
    hdr[14] = 40;
    hdr[18] = (unsigned char)(w & 0xFF);
    hdr[19] = (unsigned char)((w >> 8) & 0xFF);
    hdr[20] = (unsigned char)((w >> 16) & 0xFF);
    hdr[21] = (unsigned char)((w >> 24) & 0xFF);
    hdr[22] = (unsigned char)(h & 0xFF);
    hdr[23] = (unsigned char)((h >> 8) & 0xFF);
    hdr[24] = (unsigned char)((h >> 16) & 0xFF);
    hdr[25] = (unsigned char)((h >> 24) & 0xFF);
    hdr[26] = 1;
    hdr[28] = 24;
    hdr[34] = (unsigned char)(img_size & 0xFF);
    hdr[35] = (unsigned char)((img_size >> 8) & 0xFF);
    hdr[36] = (unsigned char)((img_size >> 16) & 0xFF);
    hdr[37] = (unsigned char)((img_size >> 24) & 0xFF);

    FILE* fp = fopen(path, "wb");
    if (!fp) { free(rgba); return 0; }
    fwrite(hdr, 1, 54, fp);
    unsigned char* row = (unsigned char*)calloc((size_t)row_stride, 1);
    for (int y = h - 1; y >= 0; --y) {
        const unsigned char* src = rgba + (size_t)y * (size_t)w * 4;
        for (int x = 0; x < w; ++x) {
            row[x * 3 + 0] = src[x * 4 + 2]; /* B */
            row[x * 3 + 1] = src[x * 4 + 1]; /* G */
            row[x * 3 + 2] = src[x * 4 + 0]; /* R */
        }
        fwrite(row, 1, (size_t)row_stride, fp);
    }
    free(row);
    fclose(fp);
    free(rgba);
    return 1;
}
