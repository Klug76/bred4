import AppKit

final class FileDropView: NSView {
    var onDrop: ((FileDropPolicy.Selection) -> Void)?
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
        let count = FileDropPolicy.localURLCount(in: draggedURLs(sender))
        if let badge = FileDropPolicy.badgeCount(forLocalItems: count) {
            sender.numberOfValidItemsForDrop = badge
        }
        return .copy
    }

    override func draggingUpdated(_ sender: NSDraggingInfo) -> NSDragOperation {
        acceptsDrag(sender) ? .copy : []
    }

    override func prepareForDragOperation(_ sender: NSDraggingInfo) -> Bool {
        guard canAcceptDrop?() ?? true else { return false }
        return FileDropPolicy.hasLocalFileURL(in: draggedURLs(sender))
    }

    override func performDragOperation(_ sender: NSDraggingInfo) -> Bool {
        acceptDropURLs(draggedURLs(sender))
    }

    @discardableResult
    func acceptDropURLs(_ urls: [URL]) -> Bool {
        guard canAcceptDrop?() ?? true, let handler = onDrop else { return false }
        let pick = FileDropPolicy.select(from: urls)
        guard pick.refusal != nil || !pick.files.isEmpty || !pick.folders.isEmpty
        else { return false }
        handler(pick)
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
