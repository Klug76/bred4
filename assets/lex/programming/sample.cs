// Bred4 visual sample for the C# grammar.
using System;
using System.Collections.Generic;
using System.Linq;
using System.Threading.Tasks;

namespace Bred4.Sample
{
    [Serializable]
    public sealed class Report<T> where T : class
    {
        private readonly List<T> items = new();
        public string Title { get; init; } = "report";

        public async Task<int> CountAsync()
        {
            await Task.Yield();
            var count = items.Count(i => i != null);
            string verbatim = @"C:\path\with\backslashes";
            string interpolated = $"items: {count}";
            return count + verbatim.Length + interpolated.Length;
        }

        public event EventHandler? Changed;
    }
}
