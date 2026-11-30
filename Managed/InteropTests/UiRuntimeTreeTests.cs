using System.Runtime.InteropServices;
using System.Text;
using NUnit.Framework;
using GameEngine.Scripting;

namespace GameEngine.ManagedInteropTests
{
    /// <summary>
    /// Runtime UI from scripts, as the binding presents it: the style setters and their resets, Button text, and the
    /// tree calls (create a child, instantiate a layout, find a descendant, clear the children), with the wrappers
    /// they hand back.
    /// <para>
    /// Driven against the native shim's element double (Tests/NativeShim/GameEngineNativeShimUi.cpp), which mirrors
    /// the real exports' argument rules and result codes. What a style does to a layout, and whether a created
    /// element draws, is pinned against the real tree in UITests (GameUIElementHandleTests).
    /// </para>
    /// </summary>
    public class UiRuntimeTreeTests
    {
        private const string kLib = "GameEngine.Native";

        [DllImport(kLib, CallingConvention = CallingConvention.Cdecl)]
        private static extern int GE_TestUI_AddElement(
            [MarshalAs(UnmanagedType.LPUTF8Str)] string elementId,
            [MarshalAs(UnmanagedType.LPUTF8Str)] string tagLower, out ulong outInstanceId);

        [DllImport(kLib, CallingConvention = CallingConvention.Cdecl)]
        private static extern int GE_TestUI_DestroyElement(ulong instanceId);

        [DllImport(kLib, CallingConvention = CallingConvention.Cdecl)]
        private static extern int GE_TestUI_AddLayout([MarshalAs(UnmanagedType.LPUTF8Str)] string assetPath,
            [MarshalAs(UnmanagedType.LPUTF8Str)] string elementId,
            [MarshalAs(UnmanagedType.LPUTF8Str)] string tagLower);

        [DllImport(kLib, CallingConvention = CallingConvention.Cdecl)]
        private static extern int GE_TestUI_GetText(ulong instanceId, [Out] byte[]? buffer, int bufferLen,
            out int outLen);

        [DllImport(kLib, CallingConvention = CallingConvention.Cdecl)]
        private static extern int GE_TestUI_Reset();

        /// <summary>Each test builds its own elements, so the double starts empty.</summary>
        [SetUp]
        public void Reset() => Assert.That(GE_TestUI_Reset(), Is.Zero);

        private static Ui.Element Add(string elementId, string tagLower)
        {
            Assert.That(GE_TestUI_AddElement(elementId, tagLower, out ulong instanceId), Is.Zero);
            Ui.Element? element = Ui.FindElement(elementId);
            Assert.That(element, Is.Not.Null);
            Assert.That(element!.InstanceId, Is.EqualTo(instanceId));
            return element;
        }

        private static string TextOf(Ui.Element element)
        {
            Assert.That(GE_TestUI_GetText(element.InstanceId, null, 0, out int length), Is.Zero);
            byte[] buffer = new byte[length];
            Assert.That(GE_TestUI_GetText(element.InstanceId, buffer, buffer.Length, out _), Is.Zero);
            return Encoding.UTF8.GetString(buffer);
        }

        /// <summary>Every style setter and its reset succeeds on a live element.</summary>
        [Test]
        public void TheStyleSettersAndTheirResetsSucceedOnALiveElement()
        {
            Ui.Element card = Add("card", "uielement");

            Assert.That(card.SetDisplay(Ui.Display.None), Is.True);
            Assert.That(card.SetDisplay(Ui.Display.Flex), Is.True);
            Assert.That(card.ResetDisplay(), Is.True);
            Assert.That(card.SetBackgroundImage("Cards/HO-001.jpg"), Is.True);
            Assert.That(card.SetBackgroundImage(null), Is.True, "null hands the image back to the stylesheet");
            Assert.That(card.SetBackgroundColor(0xFF203040u), Is.True);
            Assert.That(card.ResetBackgroundColor(), Is.True);
            Assert.That(card.SetBackgroundSize(Ui.BackgroundSizeMode.Cover), Is.True);
            Assert.That(card.SetBackgroundSize(Ui.BackgroundSizeMode.Explicit, 100f, true, -1f), Is.True,
                "a negative axis is auto");
            Assert.That(card.ResetBackgroundSize(), Is.True);
            Assert.That(card.SetBackgroundPosition(50f, true, 0f, false), Is.True);
            Assert.That(card.ResetBackgroundPosition(), Is.True);
            foreach (Ui.UiLength length in new[] { Ui.UiLength.Left, Ui.UiLength.Top, Ui.UiLength.Width, Ui.UiLength.Height })
            {
                Assert.That(card.SetLength(length, 25f, isPercent: true), Is.True, length.ToString());
                Assert.That(card.ResetLength(length), Is.True, length.ToString());
            }
            Assert.That(card.SetLength(Ui.UiLength.Left, -12f), Is.True, "a negative offset is a real position");
            Assert.That(card.SetOpacity(0.5f), Is.True);
            Assert.That(card.ResetOpacity(), Is.True);
            Assert.That(card.SetEnabled(false), Is.True);
            Assert.That(card.SetEnabled(true), Is.True);
        }

        /// <summary>A value CSS would refuse, or an element that no longer exists, makes a call return false or null.</summary>
        [Test]
        public void AValueOutOfRangeOrADeadElementIsRefused()
        {
            Ui.Element card = Add("card", "uielement");

            Assert.That(card.SetDisplay((Ui.Display)7), Is.False);
            Assert.That(card.SetBackgroundSize((Ui.BackgroundSizeMode)9), Is.False);
            Assert.That(card.SetBackgroundSize(Ui.BackgroundSizeMode.Explicit, float.NaN), Is.False);
            Assert.That(card.SetBackgroundPosition(float.PositiveInfinity, false, 0f, false), Is.False);
            Assert.That(card.SetLength((Ui.UiLength)4, 1f), Is.False);
            Assert.That(card.SetLength(Ui.UiLength.Width, -1f), Is.False, "a negative width");
            Assert.That(card.SetLength(Ui.UiLength.Height, float.NaN), Is.False);
            Assert.That(card.SetOpacity(float.NaN), Is.False);

            Assert.That(GE_TestUI_DestroyElement(card.InstanceId), Is.Zero);
            Assert.That(card.SetDisplay(Ui.Display.None), Is.False);
            Assert.That(card.SetBackgroundImage("Cards/HO-001.jpg"), Is.False);
            Assert.That(card.SetOpacity(1f), Is.False);
            Assert.That(card.SetEnabled(true), Is.False);
            Assert.That(card.CreateChild("label"), Is.Null);
            Assert.That(card.FindDescendant("anything"), Is.Null);
            Assert.That(card.ClearChildren(), Is.False);
            Assert.That(card.InstantiateLayout("UI/Card.uxml"), Is.False);
        }

        /// <summary>A Button takes text as a Label does.</summary>
        [Test]
        public void AButtonShowsTheTextItIsGiven()
        {
            var endTurn = (Ui.Button)Add("end-turn", "button");

            Assert.That(endTurn.SetText("End Turn"), Is.True);
            Assert.That(TextOf(endTurn), Is.EqualTo("End Turn"));
            Assert.That(endTurn.SetText(null!), Is.True, "null is the empty text");
            Assert.That(TextOf(endTurn), Is.Empty);
        }

        /// <summary>A created child comes back typed from its tag and can be used at once.</summary>
        [Test]
        public void ACreatedChildIsTypedFromItsTagAndAddressableAtOnce()
        {
            Ui.Element hand = Add("hand", "uielement");

            Ui.Element? name = hand.CreateChild("label");
            Ui.Element? play = hand.CreateChild("button");
            Ui.Element? slot = hand.CreateChild("uielement");

            Assert.That(name, Is.InstanceOf<Ui.Label>());
            Assert.That(play, Is.InstanceOf<Ui.Button>());
            Assert.That(slot, Is.Not.Null.And.Not.InstanceOf<Ui.Button>());
            Assert.That(((Ui.Label)name!).SetText("Ironclad Paladin"), Is.True);
            Assert.That(slot!.SetBackgroundImage("Cards/HO-002.jpg"), Is.True);
            Assert.That(hand.CreateChild("nosuchtag"), Is.Null, "a tag nothing registered");
            Assert.That(hand.CreateChild(""), Is.Null);
        }

        /// <summary>A layout instantiated under two parents is found under each.</summary>
        [Test]
        public void ALayoutIsCopiedInAndItsElementsAreFoundUnderTheirParent()
        {
            Assert.That(GE_TestUI_AddLayout("UI/Card.uxml", "card-name", "label"), Is.Zero);
            Assert.That(GE_TestUI_AddLayout("UI/Card.uxml", "card-art", "uielement"), Is.Zero);
            Ui.Element left = Add("left-slot", "uielement");
            Ui.Element right = Add("right-slot", "uielement");

            Assert.That(left.InstantiateLayout("UI/Card.uxml"), Is.True);
            Assert.That(right.InstantiateLayout("UI/Card.uxml"), Is.True);
            Assert.That(left.InstantiateLayout("UI/Missing.uxml"), Is.False);
            Assert.That(left.InstantiateLayout(""), Is.False);

            Ui.Element? leftName = left.FindDescendant("card-name");
            Ui.Element? rightName = right.FindDescendant("card-name");
            Assert.That(leftName, Is.InstanceOf<Ui.Label>());
            Assert.That(rightName, Is.InstanceOf<Ui.Label>());
            Assert.That(leftName!.InstanceId, Is.Not.EqualTo(rightName!.InstanceId),
                "each copy's ids are found under its own parent");
            Assert.That(left.FindDescendant("left-slot"), Is.SameAs(left), "the root itself is searched");
            Assert.That(left.FindDescendant("right-slot"), Is.Null, "a sibling is not a descendant");
            Assert.That(left.FindDescendant(""), Is.Null);
        }

        /// <summary>Clearing the children ends them and theirs, and nothing else.</summary>
        [Test]
        public void ClearingTheChildrenEndsThemAndTheirDescendants()
        {
            Ui.Element list = Add("deck-list", "scrollview");
            Ui.Element row = list.CreateChild("uielement")!;
            Ui.Element rowLabel = row.CreateChild("label")!;
            Ui.Element sibling = Add("graveyard", "uielement");

            Assert.That(list.ClearChildren(), Is.True);

            Assert.That(row.IsAlive, Is.False);
            Assert.That(rowLabel.IsAlive, Is.False);
            Assert.That(list.IsAlive, Is.True, "the element itself stays");
            Assert.That(sibling.IsAlive, Is.True);
            Assert.That(list.CreateChild("uielement"), Is.Not.Null, "and takes new children");
        }
    }
}
