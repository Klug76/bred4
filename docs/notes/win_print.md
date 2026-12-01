winapi ID2D1PrintControlпредложи архитектуру диалога печати, предварительного просмотра, настройки страниц. Нужен ли IPrintDocumentPackageTargetFactory?

Короткий ответ про фабрику

Да, нужен. ID2D1Device::CreatePrintControl принимает IPrintDocumentPackageTarget. В Win32-десктопе штатно его получают именно через IPrintDocumentPackageTargetFactory::CreateDocumentPackageTargetForPrintJob (documentsource.h, CLSID_PrintDocumentPackageTargetFactory).

Альтернативы хуже:

WinRT print contract (IPrintManagerInterop) сам отдаёт target, но требует реализовать WinRT-источник документа. Для классического Win32-приложения это тяжело.
GDI-путь (StartDoc/StartPage + ID2D1DCRenderTarget) обходит ID2D1PrintControl, но теряет векторность: всё растеризуется.

Бонус фабрики: если вместо принтера передать IStream в jobOutputStream, получите XPS в файл или память. «Microsoft Print to PDF» работает просто как обычный принтер по имени.

Слои архитектуры

Главная идея: один RenderPage() на экран и принтер, а ID2D1PrintControl используется только для печати, но не для превью.

PrintSettings ──► PageMetrics ──► Paginator ──► PageSpan[]
     │                                              │
     │                          PageRenderer::RenderPage(dc, span, metrics)
     │                                  │                      │
     │                           PreviewWindow            PrintJob
     └──────────────────────────────────────────────► (ticket → target → PrintControl)
PrintSettings: HGLOBAL hDevMode/hDevNames, поля в 1/1000 дюйма, диапазоны страниц, число копий, колонтитулы. Хранится в настройках приложения.
PageMetrics: размер бумаги, печатаемая область и контентная область в DIP (1/96"). Всё считается из DEVMODE и полей, независимо от устройства.
Paginator: чистая функция «документ + PageMetrics → список страниц». Не знает ни про экран, ни про принтер. Пересчитывается при смене настроек, шрифта или документа.
PageRenderer: рисует одну страницу в ID2D1DeviceContext в DIP-координатах. Режимы: Screen или Print.
PreviewWindow: зум, навигация, фон «листа» с тенью. Вызывает тот же RenderPage с transform scale(zoom * dpi/96).
PrintJob: собирает ticket, target и print control, гонит страницы, умеет отмену. Работает в рабочем потоке.
Диалоги

Параметры страницы: PageSetupDlg с PSD_MARGINS | PSD_INTHOUSANDTHSOFINCHES. Он возвращает hDevMode, hDevNames, rtMargin и ptPaperSize. После OK пересчитываете PageMetrics и Paginator и перерисовываете превью.

Печать: PRINTDLGEX + PrintDlgEx (нужен COM, CoInitializeEx). Поля lpPageRanges, nMaxPageRanges, nCopies и флаги PD_NOCURRENTPAGE/PD_NOSELECTION по ситуации. Обрабатывайте PD_RESULT_PRINT, CANCEL, APPLY. Кнопку «Печать…» логично вызывать и из окна превью.

DEVMODE → print ticket (prntvpt.h, prntvpt.lib):

cpp
HPTPROVIDER prov;
PTOpenProvider(printerName, 1, &prov);
IStream* ticket; CreateStreamOnHGlobal(NULL, TRUE, &ticket);
PTConvertDevModeToPrintTicket(prov, dm->dmSize + dm->dmDriverExtra, dm,
                              kPTJobScope, ticket);
PTCloseProvider(prov);
LARGE_INTEGER z = {}; ticket->Seek(z, STREAM_SEEK_SET, NULL); // обязательно в начало

printerName берётся из DEVNAMES (wDeviceOffset).

Печать
cpp
IPrintDocumentPackageTargetFactory* fac;
CoCreateInstance(CLSID_PrintDocumentPackageTargetFactory, NULL,
    CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&fac));

IPrintDocumentPackageTarget* target;
fac->CreateDocumentPackageTargetForPrintJob(printerName, L"My document",
    NULL /*в принтер*/, ticket, &target);

D2D1_PRINT_CONTROL_PROPERTIES pp = {
    D2D1_PRINT_FONT_SUBSET_MODE_DEFAULT, 150.0f, D2D1_COLOR_SPACE_SRGB };
ID2D1PrintControl* pc;
d2dDevice->CreatePrintControl(wic, target, &pp, &pc);

ID2D1DeviceContext* dc;
d2dDevice->CreateDeviceContext(D2D1_DEVICE_CONTEXT_OPTIONS_NONE, &dc);

for (auto& span : pagesToPrint) {
    ID2D1CommandList* cl; dc->CreateCommandList(&cl);
    dc->SetTarget(cl);
    dc->BeginDraw();
    renderer.RenderPage(dc, span, metrics, Mode::Print);
    dc->EndDraw();
    cl->Close();
    pc->AddPage(cl, D2D1::SizeF(metrics.pageW, metrics.pageH), NULL, NULL, NULL);
    cl->Release();
}
pc->Close();

Для отмены вызывайте IPrintDocumentPackageTarget::Cancel() из UI-потока.

Превью
Рисуйте в отдельном окне через ID2D1DeviceContext + swapchain (или HwndRenderTarget, если проще). Тот же D3D11/D2D-девайс, что и у основного окна.
Для совпадения пагинации используйте естественный режим DirectWrite (CreateTextLayout, не CreateGdiCompatibleTextLayout) и DIP-метрики. Тогда экран и принтер разбивают текст одинаково.
В режиме Screen поставьте D2D1_TEXT_ANTIALIAS_MODE_GRAYSCALE, чтобы превью было ближе к печатному результату (там ClearType нет).
Страницы можно кэшировать как ID2D1CommandList (инвалидация при смене документа или настроек). Тогда зум и скролл дёшевы, а печать может переиспользовать те же списки.
Подводные камни
Нужен D3D11-девайс, даже если только печатаете: ID2D1Factory1::CreateDevice(IDXGIDevice).
AddPage ждёт ID2D1CommandList, созданный тем же девайсом, что и print control. Ресурсы (кисти, битмапы, IDWriteTextLayout) можно шарить между контекстами одного девайса.
pageSize задаётся в DIP. Ориентацию из ticket учитывайте при расчёте PageMetrics сами.
Начало координат страницы, насколько мне известно, находится в углу физического листа, а не печатаемой области (в отличие от GDI HDC). Поля меньше аппаратного минимума принтера будут обрезаны, поэтому проверьте на реальном принтере и ограничивайте поля снизу.
Для печати в рабочем потоке нужны CoInitializeEx в этом потоке и D2D1_FACTORY_TYPE_MULTI_THREADED. Если фабрика однопоточная, печатайте в UI-потоке с прогресс-диалогом.
pc->Close() блокируется, пока все страницы не записаны в пакет. Это ещё одна причина уносить печать в поток.
rasterDPI влияет только на то, что D2D вынужден растеризовать (эффекты, прозрачность). Для чистого текста и векторов он почти ни на что не влияет.

Paginator

Идея: один IDWriteTextLayout на всю ширину контента, разрыв страниц по границам строк через GetLineMetrics. Рендер страницы показывает срез этого layout со сдвигом по Y.

cpp
struct PageSpan {
    UINT32 textStart, textLen;   // для колонтитулов, поиска, выделения
    UINT32 firstLine, lineCount;
    float  yOffset;              // верх страницы внутри layout
    float  height;               // реальная высота занятых строк
};

std::vector<PageSpan> Paginate(IDWriteTextLayout* tl, const PageMetrics& m)
{
    tl->SetMaxWidth(m.contentW);
    tl->SetMaxHeight(1e7f);

    UINT32 n = 0;
    tl->GetLineMetrics(nullptr, 0, &n);                 // первый вызов: узнать n
    std::vector<DWRITE_LINE_METRICS> lm(n);
    tl->GetLineMetrics(lm.data(), n, &n);

    std::vector<PageSpan> pages;
    PageSpan cur{}; float y = 0, used = 0; UINT32 pos = 0;
    for (UINT32 i = 0; i < n; ++i) {
        float h = lm[i].height;
        if (used + h > m.contentH && cur.lineCount > 0) {   // не влезла: новая страница
            cur.height = used; cur.textLen = pos - cur.textStart;
            pages.push_back(cur);
            y += used;
            cur = { pos, 0, i, 0, y, 0 };
            used = 0;
        }
        used += h; cur.lineCount++; pos += lm[i].length;
    }
    cur.height = used; cur.textLen = pos - cur.textStart;
    pages.push_back(cur);
    return pages;
}

Рендер страницы:

cpp
dc->PushAxisAlignedClip(D2D1::RectF(m.left, m.top, m.left + m.contentW, m.top + span.height),
                        D2D1_ANTIALIAS_MODE_ALIASED);
dc->DrawTextLayout(D2D1::Point2F(m.left, m.top - span.yOffset), tl, brush);
dc->PopAxisAlignedClip();
// колонтитулы и номер страницы рисуются отдельно, вне клипа

Клип по span.height, а не по contentH, иначе в зазоре внизу проглянет верх следующей строки.

Заметки:

Если строка выше contentH, условие lineCount > 0 не даёт зациклиться: она займёт страницу целиком.
Для вдов и сирот, «не разрывать абзац» и ручных разрывов добавьте проверку перед закрытием страницы: откатить i назад на нужное число строк.
Для больших документов layout строится по абзацам или блокам, а пагинация идёт инкрементально в рабочем потоке. Тогда yOffset считается внутри блока.
В layout не должно быть ничего, зависящего от экрана (SetMaxWidth в DIP, естественный режим измерения).
Окно превью
PreviewWindow
 ├─ state: pages[], pageIdx, zoom, scrollX/Y, generation
 ├─ cache: LRU<pageIdx, ID2D1CommandList*>
 └─ Paint():
     1. вычислить sheetRect = paperSize * zoom * dpi/96, центрировать, учесть скролл
     2. залить фон, нарисовать тень и белый лист
     3. SetTransform(Scale(zoom*dpi/96) * Translate(sheetRect.topLeft))
     4. cl = cache.get(pageIdx) ?: record(RenderPage(span, Screen))
     5. dc->DrawImage(cl)   // или RenderPage напрямую при малых документах

Сообщения:

Сообщение	Действие
WM_SIZE	Ресайз swapchain, пересчёт «вписать по ширине/странице»
WM_MOUSEWHEEL	Скролл; с Ctrl меняет zoom вокруг курсора
WM_KEYDOWN	PgUp/PgDn, Home/End, Ctrl+0 (вписать), Ctrl+P (печать)
WM_DPICHANGED	Сброс кэша, пересчёт масштаба
WM_APP_PAGINATED	Принять pages[], если generation совпадает, и перерисовать

Инвалидация: любое изменение настроек, документа или шрифта увеличивает generation, очищает кэш и запускает пересчёт в потоке. Результат со старым generation отбрасывается. Пока идёт пересчёт, превью показывает старую страницу.

Режимы отображения: одна страница, две подряд, непрерывный скролл. Все они сводятся к списку sheetRect для видимых страниц, а цикл рендера один.

Печать из превью: PrintJob берёт те же pages[] и RenderPage(..., Mode::Print). Командные списки превью переиспользовать можно, если режимы Screen и Print отличаются только антиалиасингом, но надёжнее записывать их заново.