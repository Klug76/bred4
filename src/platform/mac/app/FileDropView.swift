import AppKit

final class FileDropView: NSView {
    var onDropFile: ((URL) -> Void)?
    var canAcceptDrop: (() -> Bool)?

    override init(frame frameRect: NSRect) {
        super.init(frame: frameRect)
        registerForDraggedTypes([.fileURL])
    }

    required init?(coder: NSCoder) {
        fatalError("not supported")
    }

    override func wantsPeriodicDraggingUpdates() -> Bool {
        false
    }

    override func draggingEntered(_ sender: NSDraggingInfo) -> NSDragOperation {
        guard acceptsDrag(sender) else { return [] }
        sender.numberOfValidItemsForDrop = 1
        return .copy
    }

    override func draggingUpdated(_ sender: NSDraggingInfo) -> NSDragOperation {
        acceptsDrag(sender) ? .copy : []
    }

    override func prepareForDragOperation(_ sender: NSDraggingInfo) -> Bool {
        guard canAcceptDrop?() ?? true else { return false }
        return FileDropPolicy.firstDropURL(from: draggedURLs(sender)) != nil
    }

    override func performDragOperation(_ sender: NSDraggingInfo) -> Bool {
        acceptDropURLs(draggedURLs(sender))
    }

    @discardableResult
    func acceptDropURLs(_ urls: [URL]) -> Bool {
        guard canAcceptDrop?() ?? true,
              let url = FileDropPolicy.firstDropURL(from: urls),
              let handler = onDropFile else { return false }
        handler(url)
        return true
    }

    private func acceptsDrag(_ sender: NSDraggingInfo) -> Bool {
        guard canAcceptDrop?() ?? true,
              sender.draggingSourceOperationMask.contains(.copy),
              sender.draggingPasteboard.availableType(from: [.fileURL]) != nil
        else { return false }
        return true
    }

    private func draggedURLs(_ sender: NSDraggingInfo) -> [URL] {
        let options: [NSPasteboard.ReadingOptionKey: Any] = [
            .urlReadingFileURLsOnly: true,
        ]
        return sender.draggingPasteboard.readObjects(
            forClasses: [NSURL.self], options: options) as? [URL] ?? []
    }
}
