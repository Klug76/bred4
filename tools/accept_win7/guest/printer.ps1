# Guest-side printer default DEVMODE helper for the Win7 print acceptance.
# Dot-source; W7Print talks to winspool.drv directly (Win7-safe APIs).

if (-not ('W7Print' -as [type])) {
Add-Type @"
using System;
using System.Runtime.InteropServices;

public static class W7Print {
    [StructLayout(LayoutKind.Sequential, CharSet = CharSet.Unicode)]
    public struct DEVMODEW {
        [MarshalAs(UnmanagedType.ByValArray, SizeConst = 32)] public char[] dmDeviceName;
        public ushort dmSpecVersion, dmDriverVersion, dmSize, dmDriverExtra;
        public uint dmFields;
        public short dmOrientation, dmPaperSize, dmPaperLength, dmPaperWidth,
                     dmScale, dmCopies, dmDefaultSource, dmPrintQuality;
        public short dmColor, dmDuplex, dmYResolution, dmTTOption, dmCollate;
        [MarshalAs(UnmanagedType.ByValArray, SizeConst = 32)] public char[] dmFormName;
        public ushort dmLogPixels;
        public uint dmBitsPerPel, dmPelsWidth, dmPelsHeight, dmDisplayFlags,
                    dmDisplayFrequency, dmICMMethod, dmICMIntent, dmMediaType,
                    dmDitherType, dmReserved1, dmReserved2, dmPanningWidth,
                    dmPanningHeight;
    }

    [StructLayout(LayoutKind.Sequential, CharSet = CharSet.Unicode)]
    struct PRINTER_INFO_2W {
        public IntPtr pServerName, pPrinterName, pShareName, pPortName,
            pDriverName, pComment, pLocation, pDevMode, pSepFile,
            pPrintProcessor, pDatatype, pParameters, pSecurityDescriptor;
        public uint Attributes, Priority, DefaultPriority, StartTime,
            UntilTime, Status, cJobs, AveragePPM;
    }

    [DllImport("winspool.drv", SetLastError = true, CharSet = CharSet.Unicode)]
    static extern bool OpenPrinterW(string pPrinterName, out IntPtr phPrinter, IntPtr pDefault);
    [StructLayout(LayoutKind.Sequential)]
    struct PRINTER_DEFAULTSW { public IntPtr pDatatype; public IntPtr pDevMode; public uint DesiredAccess; }
    const uint PRINTER_ALL_ACCESS = 0x000F000C;

    static IntPtr OpenAll(string printer, out IntPtr h) {
        PRINTER_DEFAULTSW pd = new PRINTER_DEFAULTSW();
        pd.DesiredAccess = PRINTER_ALL_ACCESS;
        IntPtr pdPtr = Marshal.AllocHGlobal(Marshal.SizeOf(typeof(PRINTER_DEFAULTSW)));
        try {
            Marshal.StructureToPtr(pd, pdPtr, false);
            if (!OpenPrinterW(printer, out h, pdPtr))
                throw new Exception("OpenPrinter failed: " + Marshal.GetLastWin32Error());
            return IntPtr.Zero;
        } finally {
            Marshal.FreeHGlobal(pdPtr);
        }
    }
    [DllImport("winspool.drv", SetLastError = true, CharSet = CharSet.Unicode)]
    static extern bool ClosePrinter(IntPtr hPrinter);
    [DllImport("winspool.drv", SetLastError = true, CharSet = CharSet.Unicode, EntryPoint = "DocumentPropertiesW")]
    static extern int DocumentPropertiesW(IntPtr hwnd, IntPtr hPrinter, string pDeviceName,
        IntPtr pDevModeOutput, IntPtr pDevModeInput, int fMode);
    [DllImport("winspool.drv", SetLastError = true, CharSet = CharSet.Unicode)]
    static extern bool GetPrinterW(IntPtr hPrinter, uint Level, IntPtr pPrinter, uint cbBuf, out uint pcbNeeded);
    [DllImport("winspool.drv", SetLastError = true, CharSet = CharSet.Unicode)]
    static extern bool SetPrinterW(IntPtr hPrinter, uint Level, IntPtr pPrinter, uint Command);
    [DllImport("winspool.drv", SetLastError = true, CharSet = CharSet.Unicode)]
    static extern bool SetDefaultPrinterW(string pszPrinter);

    const int DM_OUT_BUFFER = 2;
    const int DM_IN_BUFFER = 8;

    public static string SetDefaultPrinter(string printer) {
        if (SetDefaultPrinterW(printer)) return null;
        return "SetDefaultPrinter failed: " + Marshal.GetLastWin32Error();
    }

    public static short[] GetDefaults(string printer) {
        IntPtr h;
        OpenAll(printer, out h);
        try {
            int size = DocumentPropertiesW(IntPtr.Zero, h, printer, IntPtr.Zero, IntPtr.Zero, 0);
            if (size <= 0) throw new Exception("DocumentProperties size failed: " + size);
            IntPtr dm = Marshal.AllocHGlobal(size);
            try {
                int rc = DocumentPropertiesW(IntPtr.Zero, h, printer, dm, IntPtr.Zero, DM_OUT_BUFFER);
                if (rc < 0) throw new Exception("DocumentProperties get failed: " + rc);
                DEVMODEW d = (DEVMODEW)Marshal.PtrToStructure(dm, typeof(DEVMODEW));
                return new short[] { d.dmPaperSize, d.dmOrientation, d.dmCopies,
                                     d.dmColor, (short)(d.dmFields & 0xFFFF) };
            } finally { Marshal.FreeHGlobal(dm); }
        } finally { ClosePrinter(h); }
    }

    public static string SetDefaults(string printer, short paper, short orientation,
                                      short copies, short color) {
        IntPtr h;
        try { OpenAll(printer, out h); }
        catch (Exception e) { return e.Message; }
        try {
            int size = DocumentPropertiesW(IntPtr.Zero, h, printer, IntPtr.Zero, IntPtr.Zero, 0);
            if (size <= 0) return "DocumentProperties size failed: " + size;
            IntPtr dm = Marshal.AllocHGlobal(size);
            IntPtr dm2 = Marshal.AllocHGlobal(size);
            IntPtr pi = IntPtr.Zero;
            try {
                int rc = DocumentPropertiesW(IntPtr.Zero, h, printer, dm, IntPtr.Zero, DM_OUT_BUFFER);
                if (rc < 0) return "DocumentProperties get failed: " + rc;
                DEVMODEW d = (DEVMODEW)Marshal.PtrToStructure(dm, typeof(DEVMODEW));
                if (paper > 0) { d.dmPaperSize = paper; d.dmFields |= 0x2; }
                if (orientation > 0) { d.dmOrientation = orientation; d.dmFields |= 0x1; }
                if (copies > 0) { d.dmCopies = copies; d.dmFields |= 0x100; }
                if (color > 0) { d.dmColor = color; d.dmFields |= 0x800; }
                Marshal.StructureToPtr(d, dm2, false);
                rc = DocumentPropertiesW(IntPtr.Zero, h, printer, dm2, dm2,
                                         DM_IN_BUFFER | DM_OUT_BUFFER);
                if (rc < 0) return "DocumentProperties apply failed: " + rc;
                uint needed = 0;
                GetPrinterW(h, 2, IntPtr.Zero, 0, out needed);
                if (needed == 0) return "GetPrinter size failed: " + Marshal.GetLastWin32Error();
                pi = Marshal.AllocHGlobal((int)needed);
                if (!GetPrinterW(h, 2, pi, needed, out needed))
                    return "GetPrinter failed: " + Marshal.GetLastWin32Error();
                PRINTER_INFO_2W info = (PRINTER_INFO_2W)Marshal.PtrToStructure(pi, typeof(PRINTER_INFO_2W));
                info.pDevMode = dm2;
                Marshal.StructureToPtr(info, pi, false);
                if (!SetPrinterW(h, 2, pi, 0))
                    return "SetPrinter failed: " + Marshal.GetLastWin32Error();
            } finally {
                if (pi != IntPtr.Zero) Marshal.FreeHGlobal(pi);
                Marshal.FreeHGlobal(dm2);
                Marshal.FreeHGlobal(dm);
            }
        } finally { ClosePrinter(h); }
        return null;
    }
}
"@
}

function Get-W7PrinterDefaults {
    param([string]$Printer = 'Microsoft XPS Document Writer')
    $v = [W7Print]::GetDefaults($Printer)
    return [pscustomobject]@{
        printer = $Printer
        paper = [int]$v[0]
        orientation = [int]$v[1]
        copies = [int]$v[2]
        color = [int]$v[3]
    }
}

function Set-W7PrinterDefaults {
    param(
        [string]$Printer = 'Microsoft XPS Document Writer',
        [string]$Paper = '',          # A4 | Letter
        [string]$Orientation = '',    # portrait | landscape
        [int]$Copies = 0,
        [string]$Color = ''           # color | mono
    )
    $paperId = 0
    if ($Paper) {
        switch ($Paper.ToLower()) {
            'a4' { $paperId = 9 }
            'letter' { $paperId = 1 }
            default { throw "unknown paper: $Paper" }
        }
    }
    $oriId = 0
    if ($Orientation) {
        switch ($Orientation.ToLower()) {
            'portrait' { $oriId = 1 }
            'landscape' { $oriId = 2 }
            default { throw "unknown orientation: $Orientation" }
        }
    }
    $colId = 0
    if ($Color) {
        switch ($Color.ToLower()) {
            'mono' { $colId = 1 }
            'color' { $colId = 2 }
            default { throw "unknown color: $Color" }
        }
    }
    $rc = [W7Print]::SetDefaults($Printer, [int16]$paperId, [int16]$oriId,
                                 [int16]$Copies, [int16]$colId)
    if ($rc) { throw $rc }
}
