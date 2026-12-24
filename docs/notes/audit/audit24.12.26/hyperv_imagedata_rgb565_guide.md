# Работа с ImageData при захвате экрана Hyper-V (`GetVirtualSystemThumbnailImage`)

При вызове WMI-метода `Msvm_VirtualSystemManagementService.GetVirtualSystemThumbnailImage` (пространство имен `root\virtualization\v2`) для захвата экрана виртуальной машины (включая защищенный рабочий стол **Secure Desktop** при запросах UAC) возвращаемый массив `ImageData` представляет собой **сырой (raw) буфер пикселей в формате RGB565**, а не готовый BMP-файл с заголовками.

---

## 1. Ключевые технические нюансы буфера `ImageData`

1. **Лишние 4 байта в буфере (`Width * Height * 2 + 4`):**
   * Длина массива `ImageData` всегда на 4 байта больше расчетного размера кадра (например, для разрешения `640x480` возвращается `614 404` байта вместо `614 400`).
   * Попытка скопировать весь массив `ImageData` целиком за один вызов `Marshal.Copy` в выделенный под `Bitmap` буфер приведет к выходу за границы памяти и падению процесса (`AccessViolationException`). Копировать необходимо строго `Width * Height * 2` байт.
   * **Смещение данных:** В стандартных реализациях WMI-провайдера `vmms.exe` полезная нагрузка начинается с индекса `0` (4 служебных байта находятся в конце буфера). Если на итоговом изображении наблюдается сдвиг строки на 2 пикселя по горизонтали — значит, 4-байтный префикс расположен в начале, и читать буфер нужно со смещением `offset = 4`.

2. **Кодировка пикселей (RGB565) и выравнивание строк (`Stride`):**
   * Каждый пиксель занимает **2 байта (16-bit RGB565, Little-Endian)**: 5 бит на красный (`0xF800`), 6 бит на зеленый (`0x07E0`), 5 бит на синий (`0x001F`).
   * При сборке `System.Drawing.Bitmap` с форматом `PixelFormat.Format16bppRgb565` важно учитывать, что GDI+ выравнивает длину каждой строки (`BmpData.Stride`) по границе 4 байт. Поэтому копировать буфер нужно **построчно** (`for y in 0..Height-1`), а не единым блоком.

3. **Ограничение на запрашиваемое разрешение (ошибка `32775`):**
   * Параметры `WidthPixels` и `HeightPixels`, передаваемые в `GetVirtualSystemThumbnailImage`, не должны превышать текущее разрешение виртуального монитора гостевой ОС (`Msvm_VideoHead.CurrentHorizontalResolution` / `CurrentVerticalResolution`).
   * При запросе большего разрешения метод вернет код ошибки **`32775`** (*Invalid state for this operation*).
   * Для надежного распознавания текста (OCR) в окне UAC оптимально запрашивать разрешение **1:1** с текущим значением `Msvm_VideoHead`.

---

## 2. Примеры распаковки `ImageData` в изображение

### Вариант А: Python (`numpy` + `Pillow`)

```python
import numpy as np
from PIL import Image

def raw_rgb565_to_image(image_data: bytes, width: int, height: int, offset: int = 0) -> Image.Image:
    expected_bytes = width * height * 2
    # Отрезаем 4 служебных байта (в конце или в начале в зависимости от offset)
    pixel_bytes = image_data[offset : offset + expected_bytes]
    
    # Читаем 16-битные значения Little-Endian
    rgb565 = np.frombuffer(pixel_bytes, dtype="<u2").reshape((height, width))
    
    # Извлекаем каналы R (5 бит), G (6 бит), B (5 бит) и масштабируем в 8 бит (0..255)
    r = ((rgb565 & 0xF800) >> 11) * 255 // 31
    g = ((rgb565 & 0x07E0) >> 5) * 255 // 63
    b = (rgb565 & 0x001F) * 255 // 31
    
    rgb888 = np.dstack((r, g, b)).astype(np.uint8)
    return Image.fromarray(rgb888, mode="RGB")
```

### Вариант Б: C# (`System.Drawing.Bitmap`)

```csharp
using System;
using System.Drawing;
using System.Drawing.Imaging;
using System.Runtime.InteropServices;

public static Bitmap ConvertRawRgb565ToBitmap(byte[] imageData, int width, int height, int offset = 0)
{
    int bytesPerRow = width * 2;
    if (imageData.Length < offset + (bytesPerRow * height))
        throw new ArgumentException("Недостаточный размер буфера ImageData.");

    var bitmap = new Bitmap(width, height, PixelFormat.Format16bppRgb565);
    var rect = new Rectangle(0, 0, width, height);
    BitmapData bmpData = bitmap.LockBits(rect, ImageLockMode.WriteOnly, bitmap.PixelFormat);

    try
    {
        IntPtr destPtr = bmpData.Scan0;
        for (int y = 0; y < height; y++)
        {
            int srcIndex = offset + (y * bytesPerRow);
            IntPtr rowPtr = IntPtr.Add(destPtr, y * bmpData.Stride);
            Marshal.Copy(imageData, srcIndex, rowPtr, bytesPerRow);
        }
    }
    finally
    {
        bitmap.UnlockBits(bmpData);
    }

    return bitmap;
}
```

---

## 3. Оптимизация анализа Secure Desktop для UI-агента

* **Быстрый детект без OCR:** На Secure Desktop окно UAC (`consent.exe`) рендерится поверх сильно затемненного фона (DWM dim effect). Агент может сначала проверить среднюю яркость пикселей по краям кадра и наличие светлого прямоугольного модального окна по центру.
* **Точечный OCR:** Для подтверждения текста запроса и кнопок достаточно вырезать центральную область (ROI) из конвертированного изображения и передать ее в локальный OCR (`Windows.Media.Ocr` / Tesseract) или VLM, после чего отправить клавиши (`Alt + Y` / `Esc`) через `Msvm_Keyboard`.
