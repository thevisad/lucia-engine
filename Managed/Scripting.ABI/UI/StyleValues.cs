namespace GameEngine.Scripting
{
    public static partial class Ui
    {
        /// <summary>
        /// How an element is laid out, as CSS <c>display</c>: <see cref="None"/> hides it and its subtree, which then
        /// take no space and no input. <see cref="Element.SetDisplay"/> sets it.
        /// </summary>
        public enum Display
        {
            /// <summary>Hidden: no box, no space, no input.</summary>
            None = 0,

            /// <summary>A block box.</summary>
            Block = 1,

            /// <summary>An inline box.</summary>
            Inline = 2,

            /// <summary>A flex container, the usual display of a UI element.</summary>
            Flex = 3,
        }

        /// <summary>One of an element's box lengths, as CSS <c>left</c>, <c>top</c>, <c>width</c> and <c>height</c>.
        /// <see cref="Element.SetLength"/> sets it.</summary>
        public enum UiLength
        {
            /// <summary>CSS <c>left</c>.</summary>
            Left = 0,

            /// <summary>CSS <c>top</c>.</summary>
            Top = 1,

            /// <summary>CSS <c>width</c>.</summary>
            Width = 2,

            /// <summary>CSS <c>height</c>.</summary>
            Height = 3,
        }

        /// <summary>How a background image is sized, as CSS <c>background-size</c>.
        /// <see cref="Element.SetBackgroundSize"/> sets it.</summary>
        public enum BackgroundSizeMode
        {
            /// <summary>The image's own size.</summary>
            Auto = 0,

            /// <summary>As large as needed to cover the whole box, cropping the image.</summary>
            Cover = 1,

            /// <summary>As large as fits inside the box, showing all of the image.</summary>
            Contain = 2,

            /// <summary>The width and height given.</summary>
            Explicit = 3,
        }
    }
}
