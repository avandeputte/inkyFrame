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
             words: "Redraw this photo as a hand-inked comic book panel. Confident black ink outlines of varying weight, fine hatching for the shadows, bright saturated flat colours with solid black for dark clothing, pure white highlights on skin and hair, and a light halftone dot pattern in the background. Faces keep their real proportions and likeness, drawn in a realistic comic style, not as caricatures. Crisp and clean, like a printed comic."),
        Look(id: "novel", title: "Graphic novel",
             words: "Redraw this photo as a modern graphic novel illustration. Clean dark outlines, smooth cel shading with two or three tones per area, and a cinematic teal and orange colour grade: cool blue-green shadows and background, warm glowing skin and highlights. Detailed and polished."),
        Look(id: "cartoon", title: "Cartoon",
             words: "Redraw this photo as a detailed vector illustration traced from the photo. Thin, even, dark brown outlines around every shape, smooth flat fills with one or two soft shadow tones, and gentle natural colours: golden blonde hair, warm skin, cream, grey and black. Faces are drawn realistically with their true proportions: lifelike eyes with irises and highlights, eyebrows, lips, teeth and stubble. Only textures and the background are simplified."),
        Look(id: "neon", title: "Neon",
             words: "Redraw this photo as a digital illustration lit by neon signs at night. Dark purple and black surroundings; bright glowing lines of hot magenta and electric cyan trace the outlines of the people, hair and objects, with magenta light on one side and cyan on the other. Smooth cel shading, vivid saturated colour, objects keep their own colours, and a strong bloom around the lights."),
        Look(id: "oil", title: "Oil painting",
             words: "Repaint this photo as a vivid oil painting on canvas. Rich saturated colour, brighter and warmer than the photo, glowing skin tones and golden hair, smooth blended brushwork on the faces, visible glossy strokes on clothing and background, and soft golden light, like a lively portrait painted from life."),
        Look(id: "impasto", title: "Impasto",
             words: "Repaint this photo as a colourful impressionist painting made of small thick dabs of paint. The whole picture, faces included, is built from short separate strokes of pure bright colour laid side by side: orange, yellow, turquoise, blue, pink and red, like a fauvist mosaic of brush marks. Light, sunny and vivid, with visible paint texture everywhere, and the faces still recognisable."),
        Look(id: "vivid", title: "Vivid pop",
             words: "Redraw this photo as a vivid pop illustration. Bold shapes with painterly edges and hardly any outlines, skin and hair shaded in planes of hot pink, orange and yellow, surroundings in electric cyan, magenta and deep blue, strong contrast, like a contemporary editorial poster."),
        Look(id: "popart", title: "Pop art",
             words: "Redraw this photo as flat pop art. Large simple areas of pure saturated colour with hard edges, thin black outlines, two-tone shading on the faces in yellow, pink and orange, bright red lips, and the background simplified into plain bold blocks of violet and electric blue. Graphic and punchy, like a screen print."),
        Look(id: "flat", title: "Flat poster",
             words: "Redraw this photo as a flat vector illustration with no outlines. Shapes are defined only by flat blocks of colour with crisp edges, three or four tones per area. Faces keep their real features and likeness, with natural warm skin tones and clear eyes, eyebrows, smiles and teeth. Clothing, objects and background are simplified, and small print and patterns are left out. Warm, slightly muted colours: golden hair, peach skin, cream, orange, deep red, slate blue and charcoal."),
        Look(id: "vintage", title: "Vintage poster",
             words: "Redraw this photo as a mid-century travel poster. Flat simplified shapes, a limited palette of faded brick red, navy, cream and warm grey, subtle paper grain and slightly worn ink like an old lithograph, and a thin cream border around the picture."),
        Look(id: "stone", title: "Stone carving",
             words: "Redraw this photo as a line engraving etched into pale, weathered grey stone that fills the whole picture from edge to edge. Everything is drawn with dark, clearly visible incised lines and hatched shading, with the darkest areas such as hair and clothing shaded deeply, like a charcoal sketch scratched into the surface, not a sculpted relief. Monochrome warm grey, with scratches, stains and worn texture across the stone."),
        Look(id: "halftone", title: "Pop halftone",
             words: "Redraw this photo as a three-colour pop art halftone print. A golden yellow base with the highlights left yellow, midtones built from a regular grid of red-orange dots that grow with darkness, and all shadows and dark areas in solid royal blue. Only yellow, red-orange and blue, with the dot screen visible throughout."),
        Look(id: "duotone", title: "Red and blue halftone",
             words: "Redraw this photo as a high-contrast halftone print split into wide vertical bands that alternate between pure red and pure blue. Inside each band the picture is printed in that one colour with a fine dot screen; highlights are plain white and the deepest shadows are solid black."),
        Look(id: "sepia", title: "Sepia halftone",
             words: "Redraw this photo as a vintage newspaper halftone print. The whole picture is made of clearly visible round dots of medium size that grow with darkness, in dark brown on cream paper. Keep a little of the original colour, faded: muted yellow, red and beige showing through the brown dots. Warm, aged and slightly dark towards the edges, like an old magazine photograph seen up close."),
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
