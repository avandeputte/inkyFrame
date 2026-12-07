import Foundation

/// A way to redraw a photo as an illustration, and the words that ask for it.
struct Look: Identifiable, Hashable, Codable {
    let id: String
    var title: String
    var words: String

    static let all: [Look] = [
        Look(id: "comic", title: "Comic",
             words: "Redraw this photo as a hand-inked comic book panel. Confident black ink outlines of varying weight, fine hatching for the shadows, bright saturated flat colours with solid black for dark clothing, pure white highlights on skin and hair, and a light halftone dot pattern in the background. Faces keep their real proportions and likeness, drawn in a realistic comic style, not as caricatures. Crisp and clean, like a printed comic."),
        Look(id: "novel", title: "Graphic novel",
             words: "Redraw this photo as a modern graphic novel illustration. Clean dark outlines, smooth cel shading with two or three tones per area, and a cinematic teal and orange colour grade: cool blue-green shadows and background, warm glowing skin and highlights. Detailed and polished."),
        Look(id: "cartoon", title: "Cartoon",
             words: "Redraw this photo as a polished digital cartoon portrait with rich detail. Clean dark brown outlines of varying weight, soft shading with two or three tones and a rosy blush on the cheeks, individually drawn locks of hair, detailed eyes with coloured irises and highlights, visible stubble, and natural colours with warm skin. The background is drawn with the same care in muted greys and golds."),
        Look(id: "neon", title: "Neon",
             words: "Redraw this photo as a digital illustration lit by neon signs at night. Dark purple and black surroundings; bright glowing lines of hot magenta and electric cyan trace the outlines of the people, hair and objects, with magenta light on one side and cyan on the other. Smooth cel shading, vivid saturated colour, objects keep their own colours, and a strong bloom around the lights."),
        Look(id: "synthwave", title: "Synthwave",
             words: "Redraw this photo as a synthwave night illustration with strong contrast. The sky glows in a smooth gradient from hot magenta low down to electric blue above, with no stars or clouds. Buildings are saturated violet and purple with deep indigo shadows and magenta light on the surfaces that face the sky. Clean dark outlines and smooth cel shading. Every person is outlined by a thick glowing neon tube line that follows the whole silhouette from head to feet, hot magenta on one side and cyan on the other, with a strong bloom; thinner glowing lines in the same colours run along the edges of buildings and objects. Lines on the ground, such as kerbs, rails and road markings, become long bright streaks of cyan and magenta light on dark indigo ground. Faces are clearly lit in pink and violet, hair picks up the magenta and cyan glow, and dark clothing stays very dark navy with blue highlights."),
        Look(id: "burst", title: "Colour burst",
             words: "Redraw this photo as an explosively colourful palette-knife painting, like faceted pop portrait art. Everything is broken into angular planes of flat, fully saturated colour. Buildings are orange, yellow, red and magenta with violet and blue shadows; the sky is replaced by large diagonal shards of hot pink, cyan and yellow; the ground is orange, red, violet and blue. Skin is built from facets of yellow, orange, pink and magenta that follow the real light and shadow; blonde hair is bright yellow and orange, dark hair deep blue and black. Dark clothing becomes facets of royal blue, crimson, green and violet with black in the folds. No outlines; thick paint with visible knife strokes and scratches. No natural greys, browns or beiges anywhere."),
        Look(id: "vivid", title: "Vivid pop",
             words: "Redraw this photo as a vivid pop illustration. Bold shapes with painterly edges and hardly any outlines, skin and hair shaded in planes of hot pink, orange and yellow, surroundings in electric cyan, magenta and deep blue, strong contrast, like a contemporary editorial poster."),
        Look(id: "popart", title: "Pop art",
             words: "Redraw this photo as flat pop art, like a bold screen print. Faces and hair are built from a few large flat shapes with hard edges and no drawn strands of hair: skin in warm peach and orange with shadow shapes in hot pink and magenta, blonde hair in bright yellow with orange shadows, dark hair in flat black with a few violet highlights, lips in clear bright red, teeth white. Hardly any outlines on the faces, only thin black lines for the eyes, the eyebrows and the edge of the smile. The background is simplified into plain blocks of violet, electric blue and magenta."),
        Look(id: "flat", title: "Flat poster",
             words: "Redraw this photo as a posterised vector portrait, the kind made by tracing a photo into flat colour shapes. No outlines and no drawn lines at all: every feature is formed by hard-edged shapes of flat colour in four or five tones that follow the real light and shadow of the photo, with strong contrast between the light and the shadow shapes under the brows, along the nose, the cheeks and the jaw, so the faces look realistic and not like a cartoon. Skin is light pink in the light and deep rose to plum in the shadows, lips are bright red, eyes dark, blonde hair is saturated golden yellow with brown shadow shapes, dark hair is near black. Clothing, objects and background are simplified to plain flat shapes, with small print and patterns left out, in dark slate blue, deep red, orange, cream and charcoal."),
        Look(id: "vintage", title: "Vintage poster",
             words: "Redraw this photo as a mid-century travel poster. Background and clothing are flat simplified shapes with strong contrast, in a limited palette of brick red, navy, slate blue, cream and a little warm grey, with large plain areas of brick red and slate blue. Faces are drawn in detail, like a vintage illustrated portrait: skin is warm cream in the light and clearly salmon pink to dusty rose in the shadow, on the cheeks, beside the nose and under the chin, with strong contrast between the two, never pink all over and never grey; eyes with irises and lashes, defined dark eyebrows, bright red lips; blonde hair is pale gold with ochre shadow shapes, dark hair deep brown with navy. Printed things such as booklets, signs and posters keep their pictures but lose their lettering, in cream and brick red. Subtle paper grain and slightly worn ink like an old lithograph, and a thin cream border around the picture."),
        Look(id: "stone", title: "Stone carving",
             words: "Redraw this photo as a line engraving etched into pale, weathered grey stone that fills the whole picture from edge to edge. Everything is drawn with dark, clearly visible incised lines and hatched shading, with the darkest areas such as hair and clothing shaded deeply, like a charcoal sketch scratched into the surface, not a sculpted relief. Monochrome warm grey, with scratches, stains and worn texture across the stone."),
        Look(id: "halftone", title: "Pop halftone",
             words: "Redraw this photo as a three-colour pop art halftone print. A golden yellow base with the highlights left yellow, midtones built from a regular grid of red-orange dots that grow with darkness, and all shadows and dark areas in solid royal blue. Only yellow, red-orange and blue, with the dot screen visible throughout. There are no drawn outlines anywhere: every shape, the eyes and the teeth included, is formed only by the dots and the solid blue."),
        Look(id: "duotone", title: "Red and blue halftone",
             words: "Redraw this photo as a high-contrast halftone print split into wide vertical bands that alternate between pure red and pure blue. Inside each band the picture is printed in that one colour with a fine dot screen; highlights are plain white and the deepest shadows are solid black."),
        Look(id: "sepia", title: "Sepia halftone",
             words: "Redraw this photo as a vintage newspaper halftone print. The whole picture is made of clearly visible round dots of medium size that grow with darkness, in dark brown on cream paper. Keep a little of the original colour, faded: muted yellow, red and beige showing through the brown dots. Warm, aged and slightly dark towards the edges, like an old magazine photograph seen up close."),
    ]

    /// What every request starts with: draw over the photo, do not invent a new picture.
    static let opening = "Rotoscope the attached photo: draw directly over it, so that every contour lies exactly on top of the photo's,"
        + " above all the outline of each face, the jaw and chin, the eyes, the mouth and each tooth. "

    /// What every request ends with: the likeness comes first.
    static let ending = " Likeness matters most. Each face keeps exactly the shape it has in the photo: soft, rounded jaws, chins and"
        + " cheeks stay soft and rounded, never squarer, sharper, longer or slimmer; eyes narrowed by a smile stay narrowed;"
        + " the nose, eyebrows and hairline are unchanged; the smile is the same and shows the teeth as they are in the photo,"
        + " separated by fine lines, neither a blank white band nor a heavy outline around each tooth. Add no facial hair:"
        + " a clean-shaven face stays clean-shaven, and faint stubble is at most a light shadow, never a moustache or a beard."
        + " Do not beautify, idealise or age anyone."
        + " Keep the framing and everything in the picture where it is. Do not add any text, signature or watermark."

    /// The looks a person wrote themselves, kept on this iPhone.
    static var mine: [Look] {
        get {
            guard let data = UserDefaults.standard.data(forKey: "looks.own") else { return [] }
            return (try? JSONDecoder().decode([Look].self, from: data)) ?? []
        }
        set { UserDefaults.standard.set(try? JSONEncoder().encode(newValue), forKey: "looks.own") }
    }

    /// A look of a person's own that is not kept yet.
    static func fresh() -> Look {
        Look(id: "own-" + UUID().uuidString, title: "", words: "")
    }

    /// The look with this id, built in or among a person's own; the first built-in one when it is gone.
    static func with(id: String, among mine: [Look]) -> Look {
        all.first { $0.id == id } ?? mine.first { $0.id == id } ?? all[0]
    }
}
