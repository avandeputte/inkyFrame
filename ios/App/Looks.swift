import Foundation

/// A way to redraw a photo as an illustration, and the words that ask for it.
struct Look: Identifiable, Hashable {
    let id: String
    let title: String
    let words: String

    /// The look a person describes themselves.
    static let own = Look(id: "own", title: "In your own words", words: "")

    static let all: [Look] = [
        Look(id: "comic", title: "Comic",
             words: "Redraw this photo as a hand-inked comic book panel. Confident black ink outlines of varying weight, fine hatching for the shadows, flat colours true to the photo, bright white highlights, and a light halftone dot pattern in the background. Crisp and clean, like a printed comic."),
        Look(id: "novel", title: "Graphic novel",
             words: "Redraw this photo as a modern graphic novel illustration. Clean dark outlines, smooth cel shading with two or three tones per area, and a cinematic teal and orange colour grade: cool blue-green shadows and background, warm glowing skin and highlights. Detailed and polished."),
        Look(id: "cartoon", title: "Cartoon",
             words: "Redraw this photo as a clean vector cartoon portrait. Thin, even, dark brown outlines, smooth flat fills with one soft shadow tone, simplified details, and a soft muted palette of warm beige, cream and grey. Neat and friendly, with natural proportions and no exaggeration."),
        Look(id: "neon", title: "Neon",
             words: "Redraw this photo as a digital illustration lit by neon signs at night. Dark purple and black surroundings, glowing magenta and cyan rim light tracing the edges of the people and objects, smooth cel shading, vivid saturated colour, and a soft bloom around the lights."),
        Look(id: "oil", title: "Oil painting",
             words: "Repaint this photo as a realistic oil painting on canvas. Smooth blended brushwork on the faces, visible glossy strokes on clothing and background, warm rich colour, soft golden light and gentle highlights, like a portrait painted from life."),
        Look(id: "impasto", title: "Impasto",
             words: "Repaint this photo as an impressionist impasto painting. Short thick dabs of paint laid on with a palette knife, visible ridges and texture everywhere, vivid broken colour with strokes of orange, yellow, blue and red side by side. The faces are built from bold strokes and stay recognisable."),
        Look(id: "vivid", title: "Vivid pop",
             words: "Redraw this photo as a vivid pop illustration. Bold shapes with painterly edges and hardly any outlines, skin and hair shaded in planes of hot pink, orange and yellow, surroundings in electric cyan, magenta and deep blue, strong contrast, like a contemporary editorial poster."),
        Look(id: "popart", title: "Pop art",
             words: "Redraw this photo as flat pop art. Large simple areas of pure saturated colour with hard edges, thin black outlines, two-tone shading on the faces in yellow, pink and orange, bright red lips, and the background simplified into plain bold blocks of violet and electric blue. Graphic and punchy, like a screen print."),
        Look(id: "flat", title: "Flat poster",
             words: "Redraw this photo as a minimalist flat vector illustration. No outlines: shapes are defined only by flat blocks of colour, three or four tones per area, details heavily simplified, small print and patterns left out, in a calm muted palette of cream, peach, slate blue and charcoal."),
        Look(id: "vintage", title: "Vintage poster",
             words: "Redraw this photo as a mid-century travel poster. Flat simplified shapes, a limited palette of faded brick red, navy, cream and warm grey, subtle paper grain and slightly worn ink like an old lithograph, and a thin cream border around the picture."),
        Look(id: "stone", title: "Stone carving",
             words: "Redraw this photo as a relief engraved into weathered grey stone. Monochrome grey: dark carved lines and shallow relief shading define the faces and objects, with scratches, pits and worn texture across the whole surface, like an old etched slab."),
        Look(id: "halftone", title: "Pop halftone",
             words: "Redraw this photo as a three-colour pop art halftone print. A golden yellow base with the highlights left yellow, midtones built from a regular grid of red-orange dots that grow with darkness, and all shadows and dark areas in solid royal blue. Only yellow, red-orange and blue, with the dot screen visible throughout."),
        Look(id: "duotone", title: "Red and blue halftone",
             words: "Redraw this photo as a high-contrast halftone print split into wide vertical bands that alternate between pure red and pure blue. Inside each band the picture is printed in that one colour with a fine dot screen; highlights are plain white and the deepest shadows are solid black."),
        Look(id: "sepia", title: "Sepia halftone",
             words: "Redraw this photo as a vintage newspaper halftone in warm sepia. Coarse round dark brown dots on cream paper that grow with darkness, a little faded colour only in the brightest objects, and deep shadows towards the edges, like an old magazine photograph seen up close."),
    ]

    /// What every look ends with: stay true to the photo.
    static let ending = " Keep every person recognisable, with the same face, expression, hair, clothing and pose."
        + " Keep the framing and everything in the picture where it is. Do not add any text, signature or watermark."

    static func with(id: String) -> Look {
        id == own.id ? own : all.first { $0.id == id } ?? all[0]
    }

    /// The words for this look as the person last left them.
    var wording: String {
        get { UserDefaults.standard.string(forKey: "look." + id) ?? words }
        nonmutating set {
            if newValue == words {
                UserDefaults.standard.removeObject(forKey: "look." + id)
            } else {
                UserDefaults.standard.set(newValue, forKey: "look." + id)
            }
        }
    }
}
