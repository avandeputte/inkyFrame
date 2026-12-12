import SwiftUI
import UIKit

/// One photo of the frame, as large as the screen, with what can be done with it. The small picture shows at
/// once; the photo the way the frame shows it, in its six inks, follows as soon as it has come from the frame.
struct PhotoView: View {
    let photo: FramePhoto
    @ObservedObject var session: Session

    @Environment(\.dismiss) private var dismiss
    @State private var small: UIImage?
    @State private var large: UIImage?
    @State private var loading = 0.0
    @State private var confirmDelete = false

    private var onFrame: Bool { session.status?.showing == photo.id }

    var body: some View {
        ZStack {
            Color.black.ignoresSafeArea()
            if let image = large ?? small {
                Image(uiImage: image)
                    .resizable()
                    .interpolation(large == nil ? .medium : .high)
                    .scaledToFit()
            } else {
                ProgressView()
            }
        }
        .overlay(alignment: .topLeading) {
            Button {
                dismiss()
            } label: {
                Image(systemName: "xmark")
                    .font(.headline)
                    .padding(10)
                    .background(.thinMaterial, in: Circle())
            }
            .accessibilityLabel("Close")
            .padding()
        }
        .safeAreaInset(edge: .bottom) {
            VStack(spacing: 10) {
                if large == nil, loading > 0, loading < 1 {
                    ProgressView(value: loading)
                }
                HStack(spacing: 12) {
                    Button {
                        session.show(photo.id)
                    } label: {
                        Label(onFrame ? "On the frame now" : "Show now", systemImage: "eye")
                            .frame(maxWidth: .infinity)
                    }
                    .buttonStyle(.borderedProminent)
                    .disabled(onFrame || session.sending != nil)
                    Button(role: .destructive) {
                        confirmDelete = true
                    } label: {
                        Label("Delete", systemImage: "trash")
                            .frame(maxWidth: .infinity)
                    }
                    .buttonStyle(.bordered)
                    .disabled(session.sending != nil)
                }
                // on an iPad the two buttons stay together in the middle
                .frame(maxWidth: 560)
            }
            .frame(maxWidth: .infinity)
            .padding()
            .background(.bar)
        }
        .confirmationDialog("Delete this photo from the frame?", isPresented: $confirmDelete, titleVisibility: .visible) {
            Button("Delete from the frame", role: .destructive) {
                session.delete([photo.id])
                dismiss()
            }
        }
        .environment(\.colorScheme, .dark)
        .task {
            small = await session.thumbnail(photo.id)
            large = await session.picture(photo.id) { loading = $0 }
        }
    }
}
