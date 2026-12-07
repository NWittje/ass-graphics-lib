struct TranscriptPaintGuard
{
    HWND hwnd;
    LRESULT mask;
    RedrawGuard redraw;
    explicit TranscriptPaintGuard(HWND h) : hwnd(h), mask(SendMessageW(h, EM_GETEVENTMASK, 0, 0)),
        redraw(h)
    {
        SendMessageW(hwnd, EM_SETEVENTMASK, 0, 0);
    }
    ~TranscriptPaintGuard()
    {
        SendMessageW(hwnd, EM_SETEVENTMASK, 0, mask);
        redraw.restore();
        InvalidateRect(hwnd, nullptr, TRUE);
    }
};
struct TranscriptMutation
{
    Control *control;
    explicit TranscriptMutation(Control *p) : control(p) { p->transcript_updating = true; }
    ~TranscriptMutation() { control->transcript_updating = false; }
};
// Included once after Control: literal Rich Edit transcript admission and bulk update.
static Control *transcript_control(ag_handle h)
{
    auto p = get<Control>(h, Kind::Control);
    p->ui();
    require(p->type == AG_TRANSCRIPT, L"This endpoint requires AG_TRANSCRIPT");
    require(!p->transcript_updating, L"Transcript update is in progress", HRESULT_FROM_WIN32(ERROR_BUSY));
    return p;
}
static ag_transcript_view transcript_view(Control *p)
{
    auto &data = *p->transcript;
    CHARRANGE selection{};
    SendMessageW(p->hwnd, EM_EXGETSEL, 0, reinterpret_cast<LPARAM>(&selection));
    const auto line = SendMessageW(p->hwnd, EM_GETFIRSTVISIBLELINE, 0, 0);
    const auto cp = LONG(std::max(LRESULT(0), SendMessageW(p->hwnd, EM_LINEINDEX, line, 0)));
    POINTL point{};
    SendMessageW(p->hwnd, EM_POSFROMCHAR, reinterpret_cast<WPARAM>(&point), cp);
    return {sizeof(ag_transcript_view), data.external(selection.cpMin), data.external(selection.cpMax),
            data.external(cp), point.y * 96.f / dpi(p->hwnd), 0};
}
static void transcript_restore(Control *p, const ag_transcript_view &view)
{
    auto &data = *p->transcript;
    CHARRANGE selection{data.native(data.clamp(view.selection_start)),
                        data.native(data.clamp(view.selection_end))};
    SendMessageW(p->hwnd, EM_EXSETSEL, 0, reinterpret_cast<LPARAM>(&selection));
    POINTL point{};
    SendMessageW(p->hwnd, EM_POSFROMCHAR, reinterpret_cast<WPARAM>(&point), data.native(data.clamp(view.anchor)));
    auto scroll = p->text_scroll_position();
    const auto target = int64_t(scroll.y) + point.y - std::llround(view.anchor_offset_dips * dpi(p->hwnd) / 96.);
    scroll.y = LONG(std::clamp(target, int64_t(0), int64_t(LONG_MAX)));
    SendMessageW(p->hwnd, EM_SETSCROLLPOS, 0, reinterpret_cast<LPARAM>(&scroll));
}
static void transcript_format(Control *p)
{
    const auto &d = *p->transcript;
    auto select = [&](uint32_t first, uint32_t last) {
        CHARRANGE range{p->transcript->native(first), p->transcript->native(last)};
        SendMessageW(p->hwnd, EM_EXSETSEL, 0, reinterpret_cast<LPARAM>(&range));
    };
    CHARFORMAT2W format{};
    format.cbSize = sizeof(format);
    format.dwMask = CFM_FACE | CFM_SIZE | CFM_COLOR | CFM_ITALIC | CFM_BOLD | CFM_UNDERLINE |
                    CFM_STRIKEOUT | CFM_LINK | CFM_PROTECTED;
    format.yHeight = std::max(1L, LONG(std::lround(p->context->theme.font_size * 15.f)));
    wcsncpy_s(format.szFaceName, p->context->theme.font_family, _TRUNCATE);
    const auto foreground = p->context->theme.foreground;
    format.crTextColor = RGB(BYTE(foreground.r * 255), BYTE(foreground.g * 255), BYTE(foreground.b * 255));
    require(SendMessageW(p->hwnd, EM_SETCHARFORMAT, SCF_ALL, reinterpret_cast<LPARAM>(&format)) != 0,
            L"Transcript base formatting failed", E_FAIL);
    select(0, d.length);
    PARAFORMAT2 paragraph{};
    paragraph.cbSize = sizeof(paragraph);
    paragraph.dwMask = PFM_ALIGNMENT;
    paragraph.wAlignment = PFA_LEFT;
    require(SendMessageW(p->hwnd, EM_SETPARAFORMAT, 0, reinterpret_cast<LPARAM>(&paragraph)) != 0,
            L"Transcript base paragraph formatting failed", E_FAIL);
    // Keep the original semantic recipe (notably explicit versus default size).
    // Coalesce only its application, without allocating a second run vector.
    for (size_t i = 0; i < d.characters.size();)
    {
        const auto &run = d.characters[i];
        CHARFORMAT2W character{};
        character.cbSize = sizeof(character);
        character.dwMask = CFM_SIZE | CFM_ITALIC;
        character.yHeight = run.size_points == 0 ? format.yHeight : LONG(std::lround(run.size_points * 20.f));
        character.dwEffects = run.flags & AG_TRANSCRIPT_ITALIC ? CFE_ITALIC : 0;
        uint32_t end = run.start + run.length;
        ++i;
        while (i < d.characters.size())
        {
            const auto &next = d.characters[i];
            const LONG height = next.size_points == 0 ? format.yHeight : LONG(std::lround(next.size_points * 20.f));
            if (next.start != end || height != character.yHeight || next.flags != run.flags)
                break;
            end += next.length;
            ++i;
        }
        if (character.yHeight == format.yHeight && !character.dwEffects)
            continue;
        select(run.start, end);
        require(SendMessageW(p->hwnd, EM_SETCHARFORMAT, SCF_SELECTION,
                             reinterpret_cast<LPARAM>(&character)) != 0, L"Transcript character formatting failed", E_FAIL);
    }
    for (uint32_t i = 0; i < d.paragraphs.size(); ++i)
    {
        const auto &run = d.paragraphs[i];
        if (!run.alignment) continue; // Whole-document base is already left.
        auto first = p->transcript->native(run.start);
        CHARRANGE range{first, std::max(first, p->transcript->native(run.start + run.length) - 1)};
        SendMessageW(p->hwnd, EM_EXSETSEL, 0, reinterpret_cast<LPARAM>(&range));
        paragraph.wAlignment = run.alignment ? PFA_RIGHT : PFA_LEFT;
        require(SendMessageW(p->hwnd, EM_SETPARAFORMAT, 0, reinterpret_cast<LPARAM>(&paragraph)) != 0,
                L"Transcript paragraph formatting failed", E_FAIL);
    }
}
namespace ag
{
static LRESULT transcript_font(Control *p, HWND h, WPARAM w, LPARAM l)
{
    const auto view = transcript_view(p);
    TranscriptMutation mutation{p};
    TranscriptPaintGuard guard{h};
    const auto result = DefSubclassProc(h, WM_SETFONT, w, l);
    transcript_format(p);
    transcript_restore(p, view);
    return result;
}
}
ag_result ag_transcript_view_get(ag_handle h, ag_transcript_view *view)
{
    return api([&] {
        auto p = transcript_control(h);
        require(view && view->size == sizeof(*view), L"Invalid transcript view descriptor");
        *view = transcript_view(p);
    });
}
ag_result ag_transcript_view_set(ag_handle h, const ag_transcript_view *view)
{
    return api([&] {
        auto p = transcript_control(h);
        require(view && view->size == sizeof(*view) && !view->reserved &&
                    finite(view->anchor_offset_dips) && std::abs(view->anchor_offset_dips) <= 10000000 &&
                    view->selection_start <= view->selection_end &&
                    p->transcript->boundary(view->selection_start) && p->transcript->boundary(view->selection_end) &&
                    p->transcript->boundary(view->anchor), L"Invalid transcript view/range");
        transcript_restore(p, *view);
    });
}
ag_result ag_transcript_set(ag_handle h, const ag_transcript_document *document)
{
    bool deferred{};
    const auto result = api([&] {
        auto p = transcript_control(h);
        require(document && document->size == sizeof(*document) && !document->reserved &&
                    !(document->flags & ~3u) && document->text_length <= uint32_t(LONG_MAX - 2) &&
                    (document->text || !document->text_length) &&
                    (document->characters || !document->character_count) &&
                    (document->paragraphs || !document->paragraph_count) &&
                    document->character_count <= document->text_length &&
                    document->paragraph_count <= document->text_length,
                L"Invalid transcript document descriptor");
        const auto &d = *document;
        auto data = std::make_unique<TranscriptData>();
        data->length = d.text_length;
        for (uint32_t i = 0; i < d.text_length; ++i)
        {
            const auto c = uint16_t(d.text[i]);
            require(c != 0, L"Transcript text contains NUL");
            if (c == '\r')
            {
                require(i + 1 < d.text_length && d.text[i + 1] == '\n', L"Transcript requires canonical CRLF");
                data->breaks.push_back(i++);
            }
            else if (c >= 0xd800 && c <= 0xdbff)
            {
                require(i + 1 < d.text_length && uint16_t(d.text[i + 1]) >= 0xdc00 &&
                            uint16_t(d.text[i + 1]) <= 0xdfff, L"Invalid transcript UTF-16 surrogate pair");
                data->lows.push_back(++i);
            }
            else require(c != '\n' && c != 0x0b && c != 0x0c && c != 0x85 && c != 0x2028 && c != 0x2029 &&
                         !(c >= 0xdc00 && c <= 0xdfff), L"Invalid transcript UTF-16/noncanonical line separator");
        }
        uint32_t end{};
        for (uint32_t i = 0; i < d.character_count; ++i)
        {
            const auto &run = d.characters[i];
            require(run.length && run.start >= end && run.start <= data->length &&
                        run.length <= data->length - run.start && data->boundary(run.start) &&
                        data->boundary(run.start + run.length) && !(run.flags & ~1u) && finite(run.size_points) &&
                        (run.size_points == 0 || (run.size_points >= 1 && run.size_points <= 1000)),
                    L"Invalid/overlapping transcript character range");
            end = run.start + run.length;
        }
        end = 0;
        for (uint32_t i = 0; i < d.paragraph_count; ++i)
        {
            const auto &run = d.paragraphs[i];
            const auto next = std::lower_bound(data->breaks.begin(), data->breaks.end(), run.start);
            const uint32_t paragraph_end = next == data->breaks.end() ? data->length : *next + 2;
            require(run.length && run.start >= end && run.start <= data->length &&
                        run.length <= data->length - run.start && run.alignment <= 1 && !run.reserved &&
                        (!run.start || (run.start >= 2 &&
                         std::binary_search(data->breaks.begin(), data->breaks.end(), run.start - 2))) &&
                        run.start + run.length == paragraph_end, L"Invalid/overlapping transcript paragraph range");
            end = run.start + run.length;
        }
        auto view = transcript_view(p);
        if ((d.flags & AG_TRANSCRIPT_DEFER_SELECTION) &&
            ((GetFocus() == p->hwnd && view.selection_start != view.selection_end) || GetCapture() == p->hwnd))
        {
            deferred = true;
            return;
        }
        if (d.character_count) data->characters.assign(d.characters, d.characters + d.character_count);
        if (d.paragraph_count) data->paragraphs.assign(d.paragraphs, d.paragraphs + d.paragraph_count);
        TranscriptMutation mutation{p};
        TranscriptPaintGuard guard{p->hwnd};
        struct Stream
        {
            const BYTE *bytes;
            size_t remaining;
            static DWORD CALLBACK read(DWORD_PTR cookie, LPBYTE output, LONG count, LONG *copied)
            {
                auto &self = *reinterpret_cast<Stream *>(cookie);
                *copied = LONG(std::min(self.remaining, size_t(std::max(0L, count))));
                if (*copied) std::memcpy(output, self.bytes, size_t(*copied));
                self.bytes += *copied;
                self.remaining -= *copied;
                return 0;
            }
        } stream{reinterpret_cast<const BYTE *>(d.text ? d.text : L""), size_t(d.text_length) * sizeof(wchar_t)};
        EDITSTREAM edit{reinterpret_cast<DWORD_PTR>(&stream), 0, Stream::read};
        // SF_TEXT is deliberate: never send user text to the RTF parser, even
        // when it begins with an RTF/HTML/ANSI-looking header.
        SendMessageW(p->hwnd, EM_STREAMIN, SF_TEXT | SF_UNICODE, reinterpret_cast<LPARAM>(&edit));
        struct Verify
        {
            const BYTE *expected;
            size_t remaining;
            static DWORD CALLBACK compare(DWORD_PTR cookie, LPBYTE bytes, LONG count, LONG *copied)
            {
                auto &self = *reinterpret_cast<Verify *>(cookie);
                *copied = 0;
                if (count < 0 || size_t(count) > self.remaining ||
                    (count && std::memcmp(self.expected, bytes, size_t(count)) != 0))
                    return ERROR_INVALID_DATA;
                self.expected += count;
                self.remaining -= size_t(count);
                *copied = count;
                return 0;
            }
        } verify{reinterpret_cast<const BYTE *>(d.text ? d.text : L""), size_t(d.text_length) * sizeof(wchar_t)};
        EDITSTREAM echo{reinterpret_cast<DWORD_PTR>(&verify), 0, Verify::compare};
        // Verify literal UTF-16 round-trip in bounded native chunks, without
        // allocating a second full history or accepting native normalization.
        SendMessageW(p->hwnd, EM_STREAMOUT, SF_TEXT | SF_UNICODE, reinterpret_cast<LPARAM>(&echo));
        GETTEXTLENGTHEX length{GTL_PRECISE | GTL_NUMCHARS, 1200};
        if (edit.dwError || stream.remaining || echo.dwError || verify.remaining ||
            SendMessageW(p->hwnd, EM_GETTEXTLENGTHEX, reinterpret_cast<WPARAM>(&length), 0) !=
                LONG(data->length - data->breaks.size()))
        {
            SetWindowTextW(p->hwnd, L"");
            data->length = 0;
            data->breaks.clear(); data->lows.clear();
            data->characters.clear(); data->paragraphs.clear();
            p->transcript = std::move(data);
            throw Failure{E_FAIL, L"Native transcript could not retain literal text; document cleared, retry explicitly"};
        }
        p->transcript = std::move(data);
        transcript_format(p);
        transcript_restore(p, view);
        if (d.flags & AG_TRANSCRIPT_FOLLOW_END)
        {
            if (view.selection_start == view.selection_end)
            {
                CHARRANGE caret{p->transcript->native(d.text_length), p->transcript->native(d.text_length)};
                SendMessageW(p->hwnd, EM_EXSETSEL, 0, reinterpret_cast<LPARAM>(&caret));
            }
            POINT bottom{0, LONG_MAX};
            SendMessageW(p->hwnd, EM_SETSCROLLPOS, 0, reinterpret_cast<LPARAM>(&bottom));
        }
        SendMessageW(p->hwnd, EM_EMPTYUNDOBUFFER, 0, 0);
    });
    return result < 0 ? result : deferred ? S_FALSE : S_OK;
}
